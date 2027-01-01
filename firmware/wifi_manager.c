#include "wifi_manager.h"

#include <stdio.h>
#include <string.h>

#include "app_config.h"
#include "cmsis_os2.h"
#include "esp_device.h"
#include "i2c_if.h"
#include "iot_mqtt.h"

enum { EEPROM_ADDR = 0x50, EEPROM_SIZE = 256, EEPROM_PAGE = 8 };
static DevHandle g_bus;
static osMutexId_t g_lock;
static wifi_cfg_t g_cfg;
static int g_have_cfg;
static const cfg_store_io_t g_io = {wifi_mgr_cfg_io_read, wifi_mgr_cfg_io_write, NULL};

static uint32_t ticks(uint32_t ms)
{
    return (uint32_t)(((uint64_t)ms * osKernelGetTickFreq() + 999u) / 1000u);
}

/* HDF I2C1 like sensor_drv.c:41-87. The address pointer and read form one transfer. */
int wifi_mgr_cfg_io_read(void *ctx, uint16_t addr, uint8_t *buf, size_t len)
{
    (void)ctx;
    if (!g_bus || !buf || !len || addr >= EEPROM_SIZE || len > EEPROM_SIZE - (size_t)addr) return -1;
    uint8_t offset = (uint8_t)addr;
    struct I2cMsg messages[2] = {
        {.addr = EEPROM_ADDR, .buf = &offset, .len = 1},
        {.addr = EEPROM_ADDR, .buf = buf, .len = (uint16_t)len, .flags = I2C_FLAG_READ}
    };
    return I2cTransfer(g_bus, messages, 2) == 2 ? 0 : -1;
}

int wifi_mgr_cfg_io_write(void *ctx, uint16_t addr, const uint8_t *buf, size_t len)
{
    (void)ctx;
    if (!g_bus || !buf || !len || addr >= EEPROM_SIZE || len > EEPROM_SIZE - (size_t)addr) return -1;
    while (len) {
        uint8_t page[EEPROM_PAGE + 1];
        size_t n = EEPROM_PAGE - addr % EEPROM_PAGE;
        if (n > len) n = len;
        page[0] = (uint8_t)addr;
        memcpy(page + 1, buf, n);
        struct I2cMsg msg = {.addr = EEPROM_ADDR, .buf = page, .len = (uint16_t)(n + 1)};
        if (I2cTransfer(g_bus, &msg, 1) != 1) return -1;
        if (osDelay(ticks(5) + 1) != osOK) return -1;
        addr += (uint16_t)n;
        buf += n;
        len -= n;
    }
    return 0;
}

static int load_cfg(void *ctx, wifi_cfg_t *out)
{
    (void)ctx;
    int rc = cfg_store_load(&g_io, out);
    if (rc == CFG_OK && portal_validate_credentials(out->ssid, out->pwd)) rc = CFG_ERR_EMPTY;
    if (rc == CFG_OK) g_cfg = *out;
    g_have_cfg = rc == CFG_OK;
    return rc;
}

static int save_cfg(void *ctx, const wifi_cfg_t *cfg)
{
    (void)ctx;
    int rc = cfg_store_save(&g_io, cfg);
    if (!rc) {
        g_cfg = *cfg;
        g_have_cfg = 1;
    }
    return rc;
}

int wifi_mgr_init(void)
{
    if (!g_lock) g_lock = osMutexNew(NULL);
    if (!g_lock) return -1;
    if (!g_bus) g_bus = I2cOpen(APP_I2C_BUS_NUM);
    if (!g_bus) return -1;
    wifi_cfg_t cfg;
    int rc = load_cfg(NULL, &cfg);
    return rc == CFG_ERR_EMPTY ? 0 : rc;
}

const wifi_cfg_t *wifi_mgr_config(void) { return g_have_cfg ? &g_cfg : NULL; }
int wifi_mgr_has_config(void) { return g_have_cfg; }

static int format_ip(const uint8_t ip[4], char *out, size_t cap)
{
    if (!out || !cap || !(ip[0] | ip[1] | ip[2] | ip[3])) return -1;
    int n = snprintf(out, cap, "%u.%u.%u.%u", (unsigned)ip[0], (unsigned)ip[1],
                     (unsigned)ip[2], (unsigned)ip[3]);
    return n > 0 && (size_t)n < cap ? 0 : -1;
}

int wifi_mgr_is_connected(void)
{
    return EspWifiStaIsConnect() == ESP_WIFI_CONNECTED;
}

int wifi_mgr_get_ip(char *out, size_t cap)
{
    esp_sta_info info = {0};
    if (!wifi_mgr_is_connected() || EspWifiStaGetConnectInfo(&info) != 0) return -1;
    return format_ip(info.ipaddr, out, cap);
}

/* Do not use WifiStaConnect: the wrapper accepts an existing link to any SSID.
 * No credential logging here. The underlying vendor UART driver may log both fields. */
static int connect_ip(const char *ssid, const char *pwd, uint32_t timeout_ms, char ip[16])
{
    if (portal_validate_credentials(ssid, pwd) || !timeout_ms) return -1;
    uint32_t start = osKernelGetTickCount(), limit = ticks(timeout_ms);
    if (EspWifiStaDisconnect() || EspWifiStaConnect((char *)ssid, (char *)pwd)) return -1;
    while (osKernelGetTickCount() - start < limit) {
        if (!wifi_mgr_get_ip(ip, 16)) return osKernelGetTickCount() - start < limit ? 0 : -1;
        osDelay(ticks(100));
    }
    return -1;
}

int wifi_mgr_connect(const char *ssid, const char *pwd, uint32_t timeout_ms)
{
    char ip[16];
    return connect_ip(ssid, pwd, timeout_ms, ip);
}

static int scan_start(void *ctx)
{
    (void)ctx;
    return EspWifiStaStartScan();
}

static int scan_results(void *ctx, portal_ap_t *out, size_t cap, size_t *n)
{
    /* Vendor copies only ssid/auth/rssi/isUse. Keep channel zero, not stale stack data. */
    static esp_wifi_ap_info raw[ESP_WIFI_AP_LIMIT];
    (void)ctx;
    if (!out || !n) return -1;
    *n = 0;
    if (cap > PORTAL_AP_MAX) cap = PORTAL_AP_MAX;
    memset(raw, 0, sizeof(raw));
    if (EspWifiStaScanResults(raw, ESP_WIFI_AP_LIMIT)) return -1;
    for (size_t i = 0; i < ESP_WIFI_AP_LIMIT && *n < cap; ++i) {
        const esp_wifi_ap_info *a = &raw[i];
        if (!a->isUse || !a->ssid[0] || !memchr(a->ssid, 0, CFG_SSID_MAX + 1)) continue;
        size_t j = 0;
        while (j < *n && strcmp(out[j].ssid, a->ssid)) ++j;
        if (j < *n) continue;
        strcpy(out[j].ssid, a->ssid);
        out[j].auth = (uint8_t)a->auth;
        out[j].rssi = (int8_t)a->rssi;
        out[j].channel = (uint8_t)a->channel;
        ++*n;
    }
    return 0;
}

int wifi_mgr_scan(portal_ap_t *out, size_t cap, size_t *n)
{
    if (!n || !out) return -1;
    *n = 0;
    return scan_start(NULL) ? -1 : scan_results(NULL, out, cap, n);
}

int wifi_mgr_ap_open(const char *ssid, const char *pwd)
{
    if (!pwd || portal_validate_credentials(ssid, pwd)) return -1;
    return EspWifiApOpen((char *)ssid, (char *)pwd);
}

int wifi_mgr_ap_close(void) { return EspWifiApClose(); }
int wifi_mgr_ap_is_open(void) { return EspWifiApIsOpen() == ESP_WIFI_CONNECTED; }

int wifi_mgr_ap_ip(char *out, size_t cap)
{
    esp_ap_info info = {0};
    if (!wifi_mgr_ap_is_open() || EspWifiApGetInfo(&info)) return -1;
    return format_ip(info.ipaddr, out, cap);
}

/* No active reachability probe yet. Unknown must never trigger a configuration rollback. */
int wifi_mgr_internet_check(void) { return -1; }
int wifi_mgr_cloud_check(void) { return iot_mqtt_is_connected(); }

/* Single detached worker at a time. No lock is held across a blocking ESP call.
 * Publish the result and IP together: a pre-existing STA link must never satisfy a new trial. */
typedef enum { JOB_NONE, JOB_OPEN, JOB_TRIAL, JOB_CLOSE } job_kind_t;
static struct {
    job_kind_t kind;
    int busy, rc;
    char ssid[CFG_SSID_MAX + 1], pwd[CFG_PWD_MAX + 1], ip[16];
} g_job;

static void wifi_worker(void *arg)
{
    (void)arg;
    int rc;
    char ip[16] = {0};
    if (g_job.kind == JOB_TRIAL) {
        rc = connect_ip(g_job.ssid, g_job.pwd, APP_WIFI_CONNECT_TIMEOUT_MS, ip);
    } else if (g_job.kind == JOB_OPEN) {
        rc = wifi_mgr_ap_open(g_job.ssid, g_job.pwd);
    } else {
        rc = wifi_mgr_ap_close();
    }
    osMutexAcquire(g_lock, osWaitForever);
    memset(g_job.pwd, 0, sizeof(g_job.pwd));
    memcpy(g_job.ip, ip, sizeof(ip));
    g_job.rc = rc;
    g_job.busy = 0;
    osMutexRelease(g_lock);
}

/* 1 queued, 0 already closed, -1 busy or allocation failure. */
static int dispatch(job_kind_t kind, const char *ssid, const char *pwd)
{
    const osThreadAttr_t attr = {.name = "wifi_prov", .stack_size = 4096, .priority = osPriorityNormal};
    if (!g_lock || osMutexAcquire(g_lock, 0) != osOK) return -1;
    int rc = -1;
    if (!g_job.busy) {
        if (kind == JOB_CLOSE && g_job.kind == JOB_CLOSE && !g_job.rc) {
            rc = 0;
        } else {
            g_job.kind = kind;
            g_job.busy = 1;
            g_job.rc = -1;
            strcpy(g_job.ssid, ssid);
            strcpy(g_job.pwd, pwd);
            if (osThreadNew(wifi_worker, NULL, &attr)) rc = 1;
            else {
                memset(g_job.pwd, 0, sizeof(g_job.pwd));
                g_job.busy = 0;
            }
        }
    }
    osMutexRelease(g_lock);
    return rc;
}

static int job_status(job_kind_t kind, char *ip, size_t cap)
{
    if (!g_lock || osMutexAcquire(g_lock, 0) != osOK) return 0;
    int rc = 0;
    if (!g_job.busy && g_job.kind == kind) {
        rc = g_job.rc ? -1 : 1;
        if (rc > 0 && ip) {
            if (cap < sizeof(g_job.ip)) rc = -1;
            else memcpy(ip, g_job.ip, sizeof(g_job.ip));
        }
    }
    osMutexRelease(g_lock);
    return rc;
}

static int start_ap(void *ctx, const char *ssid, const char *pwd)
{
    (void)ctx;
    if (portal_validate_credentials(ssid, pwd)) return -1;
    return dispatch(JOB_OPEN, ssid, pwd);
}

static int stop_ap(void *ctx)
{
    (void)ctx;
    return dispatch(JOB_CLOSE, "", "") == 0 ? 0 : -1;
}

static int start_trial(void *ctx, const char *ssid, const char *pwd)
{
    (void)ctx;
    if (portal_validate_credentials(ssid, pwd)) return -1;
    return dispatch(JOB_TRIAL, ssid, pwd) == 1 ? 0 : -PORTAL_ERR_BUSY;
}

static int trial_ip(void *ctx, char *ip, size_t cap)
{
    (void)ctx;
    return ip && job_status(JOB_TRIAL, ip, cap) == 1 ? 0 : -1;
}

static int trial_link(void *ctx) { (void)ctx; return job_status(JOB_TRIAL, NULL, 0); }
static int ap_ready(void *ctx) { (void)ctx; return job_status(JOB_OPEN, NULL, 0); }
static int internet(void *ctx) { (void)ctx; return wifi_mgr_internet_check(); }
static int cloud(void *ctx) { (void)ctx; return wifi_mgr_cloud_check(); }
static int no_nfc(void *ctx) { (void)ctx; return -1; } /* Inject a verified four-page writer. */

void wifi_mgr_fill_prov_ops(prov_ops_t *ops, void *ctx)
{
    if (!ops) return;
    *ops = (prov_ops_t){
        .ap_open = start_ap, .ap_close = stop_ap, .ap_is_open = ap_ready,
        .scan_start = scan_start, .scan_results = scan_results,
        .sta_connect = start_trial, .sta_get_ip = trial_ip, .sta_is_connected = trial_link,
        .internet_check = internet, .cloud_check = cloud,
        .cfg_load = load_cfg, .cfg_save = save_cfg, .nfc_write_console = no_nfc, .ctx = ctx
    };
}
