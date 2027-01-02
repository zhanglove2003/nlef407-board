/* Single owner for the provisioning state machine and AP sockets. */
#include "provision_service.h"

#include <stdio.h>
#include <string.h>
#include <lwip/inet.h>
#include <lwip/sockets.h>

#include "app_config.h"
#include "cmsis_os2.h"
#include "esp_device.h"
#include "nfc_ndef.h"

extern int sensor_drv_nfc_write_record(const uint8_t *data, size_t len);
extern int sensor_drv_nfc_clear_record(void);

#ifndef CONSOLE_BASE_URL
#define CONSOLE_BASE_URL "http://192.168.1.100:8000"
#endif
#ifndef PROV_AP_SSID
#define PROV_AP_SSID "NLEF407-Setup"
#endif
#ifndef PROV_AP_PASSWORD
#define PROV_AP_PASSWORD ""
#endif
#ifndef PROV_PORTAL_IDLE_MS
#define PROV_PORTAL_IDLE_MS 600000u
#endif
#ifndef PROV_TRIAL_TIMEOUT_MS
#define PROV_TRIAL_TIMEOUT_MS 15000u
#endif
#ifndef PROV_SESSION_MAX_MS
#define PROV_SESSION_MAX_MS 600000u
#endif
#ifndef PROV_REOPEN_DELAY_MS
#define PROV_REOPEN_DELAY_MS 5000u
#endif

#define DEFAULT_AP_IP "192.168.4.1"
#define CHECK_MS 5000u
#define DONE_GRACE_MS 2500u
#define HTTP_DEADLINE_MS 1500u
#define CLOSE_LIMIT_MS (APP_WIFI_CONNECT_TIMEOUT_MS + 10000u)

/* One persistent worker handles STA, portal and NFC jobs in order. Ownership
 * of prov passes from init to this worker under the lock. No other context
 * reads the live machine or holds a lock across a Wi-Fi/I2C/socket call. */
static struct {
    osMutexId_t lock;
    provision_status_t status;
    wifi_cfg_t config;
    int have_config, worker_started, boot_running, restoring;
    int stopping, worker_busy, closing; /* protected by lock, including job handoff */
    int sta_owned; /* admitted STA/portal work must drain before worker ownership ends */
    int signoff_pending, signoff_result;
    int timed_out, allow_retry, retry_pending;
    uint32_t session_start, retry_start, random_state;
    uint32_t device_id, last_check_ms;
    int running;
} g;

static struct {
    prov_ctx_t prov;
    portal_ctx_t portal;
    int (*close_ap)(void *);
    int done_replied;
    int setup_written, close_warned; /* worker only */
    uint32_t close_start;
    char ap_ip[16];
    uint32_t address;
    /* Single-client loop: DNS reuses the HTTP workspace between requests. */
    char request[PORTAL_BODY_MAX + 1];
    char response[4608];
} server;

static void lock(void) { (void)osMutexAcquire(g.lock, osWaitForever); }
static void unlock(void) { (void)osMutexRelease(g.lock); }

static int elapsed(uint32_t start, uint32_t limit_ms)
{
    uint32_t hz = osKernelGetTickFreq();
    uint32_t ticks = osKernelGetTickCount() - start;
    return hz ? (uint64_t)ticks * 1000u >= (uint64_t)limit_ms * hz : ticks >= limit_ms;
}

static void clear_ap_locked(void)
{
    g.status.ap_ssid[0] = 0;
    memset(g.status.ap_password, 0, sizeof(g.status.ap_password));
    memset(g.status.ap_ip, 0, sizeof(g.status.ap_ip));
}

/* A selected job owns its resources until it returns, even if stop cancels
 * its queue flags. An idle resident thread is not an in-flight job. */
static int stop_complete_locked(void)
{
    return g.stopping && !g.worker_busy && !g.closing && !g.sta_owned && !g.status.active &&
           !g.restoring && !g.signoff_pending && !g.boot_running && !g.retry_pending;
}

int provision_service_stopping(void)
{
    if (!g.lock) return 0;
    lock();
    int stopping = g.stopping;
    unlock();
    return stopping;
}

int provision_service_stop_complete(void)
{
    if (!g.lock) return 1; /* No service owns any resources. */
    lock();
    int complete = stop_complete_locked();
    unlock();
    return complete;
}

/* Separate from portal activity: no request, scan or retry extends this lease. */
static void check_deadline_locked(void)
{
    if (g.running && elapsed(g.session_start, PROV_SESSION_MAX_MS)) {
        g.running = 0;
        g.timed_out = 1;
        clear_ap_locked();
    }
}

static int running(void)
{
    lock();
    check_deadline_locked();
    int value = g.running;
    unlock();
    return value;
}

static int write_setup(void)
{
    uint8_t bytes[NFC_USER_BYTES];
    int n = nfc_ndef_build_setup(bytes, sizeof(bytes));
    if (n < 0 || provision_service_stopping() || sensor_drv_nfc_write_record(bytes, (size_t)n)) {
        printf("[PROV] NFC setup unavailable\r\n");
        return -1;
    }
    return 0;
}

/* Copy only the public authority, never userinfo, query parameters or path. */
static int build_console(uint8_t *bytes)
{
    const char *base = CONSOLE_BASE_URL;
    const char *host;
    if (!strncmp(base, "https://", 8)) host = base + 8;
    else if (!strncmp(base, "http://", 7)) host = base + 7;
    else return -1;

    size_t len = strcspn(host, "/?#");
    const char *colon = memchr(host, ':', len);
    if (!len || len >= NFC_USER_BYTES || colon == host) return -1;
    if (colon) {
        unsigned port = 0;
        for (const char *s = colon + 1; s < host + len; ++s) {
            if (*s < '0' || *s > '9') return -1;
            port = port * 10u + (unsigned)(*s - '0');
            if (port > 65535) return -1;
        }
        if (!port) return -1;
        if (port == 80) len = (size_t)(colon - host);
    }
    /* https:// + /console?d= + six MAC digits leave 23 host:port bytes. */
    if (len > 23) return -1;
    char url[NFC_USER_BYTES];
    lock();
    uint32_t id = g.device_id;
    unlock();
    int n = snprintf(url, sizeof(url), "https://%.*s/console?d=%06lx",
                     (int)len, host, (unsigned long)id);
    if (n < 0 || n > 48) return -1; /* stricter than the physical 56-byte payload */
    return nfc_ndef_build_console(bytes, NFC_USER_BYTES, url);
}

static int write_console(void *ctx)
{
    uint8_t bytes[NFC_USER_BYTES];
    (void)ctx;
    int n = build_console(bytes);
    if (n < 0) {
        printf("[PROV] NFC URL invalid or too long; using setup URI\r\n");
        (void)write_setup();
        return -1;
    }
    if (provision_service_stopping() || sensor_drv_nfc_write_record(bytes, (size_t)n)) {
        printf("[PROV] NFC console unavailable\r\n");
        return -1;
    }
    return 0;
}

int provision_service_nfc_restore(uint32_t now_ms)
{
    (void)now_ms;
    if (!g.lock) return -1;
    lock();
    if (g.stopping || g.status.active || g.restoring || g.signoff_pending) {
        unlock();
        return -1;
    }
    g.restoring = 1;
    unlock();
    int rc = write_console(NULL);
    lock();
    g.restoring = 0;
    unlock();
    return rc;
}

int provision_service_nfc_request_signoff(uint32_t now_ms)
{
    (void)now_ms;
    if (!g.lock || osMutexAcquire(g.lock, 0) != osOK) return -1;
    int rc = 0;
    if (g.stopping || !g.worker_started || g.status.active || g.restoring) rc = -1;
    else if (!g.signoff_result) g.signoff_pending = 1; /* coalesce even during I/O */
    unlock();
    return rc;
}

int provision_service_nfc_signoff_result(void)
{
    if (!g.lock || osMutexAcquire(g.lock, 0) != osOK) return 0;
    int rc = g.signoff_result;
    g.signoff_result = 0;
    unlock();
    return rc;
}

static void signoff(void)
{
    /* The driver rechecks ownership, clears and verifies all pages. Never
     * rewrite an unrelated tag after a failed clear, even on an I/O error. */
    int cleared = !provision_service_stopping() && sensor_drv_nfc_clear_record() == 0;
    if (cleared && !provision_service_stopping()) {
        if (provision_service_has_config()) (void)write_console(NULL);
        else (void)write_setup();
    }
    lock();
    g.signoff_result = g.stopping ? 0 : (cleared ? 1 : -1);
    g.signoff_pending = 0;
    unlock();
}

/* prov_tick requests AP shutdown upon entering DONE. Defer just that close
 * for one browser /status poll, bounded even if AP+STA cannot coexist. */
static int close_after_reply(void *ctx)
{
    if (running() && server.prov.stage == PROV_DONE && !server.done_replied &&
        osKernelGetTickCount() - server.prov.stage_started_ms < DONE_GRACE_MS) return -1;
    return server.close_ap(ctx);
}

static int cached_load(void *ctx, wifi_cfg_t *cfg)
{
    (void)ctx;
    const wifi_cfg_t *saved = wifi_mgr_config(); /* already read by wifi_mgr_init */
    if (!saved) return -1;
    *cfg = *saved;
    return 0;
}

int provision_service_init(uint32_t now_ms)
{
    if (g.lock) {
        lock();
        if (g.stopping && !stop_complete_locked()) {
            unlock();
            return -1; /* The previous shell session still owns the radio/NFC. */
        }
        if (g.stopping) {
            memset(&g.status, 0, sizeof(g.status));
            g.timed_out = 0;
        }
        g.stopping = 0; /* Reuse the resident worker, config and mutex. */
        unlock();
        return 0;
    }
    if (wifi_mgr_init()) return -1;
    prov_ops_t ops;
    wifi_mgr_fill_prov_ops(&ops, NULL);
    server.close_ap = ops.ap_close;
    ops.ap_close = close_after_reply;
    ops.cfg_load = cached_load;
    ops.nfc_write_console = write_console;
    prov_init(&server.prov, &ops, now_ms);
    server.prov.portal_idle_ms = PROV_PORTAL_IDLE_MS;
    server.prov.trial_timeout_ms = PROV_TRIAL_TIMEOUT_MS;
    g.device_id = now_ms; /* Non-secret boot fallback until an AP MAC is available. */
    g.have_config = server.prov.has_valid_cfg;
    g.config = server.prov.current_cfg;
    g.lock = osMutexNew(NULL);
    return g.lock ? 0 : -1;
}

void provision_service_get_status(provision_status_t *out)
{
    if (!out) return;
    if (!g.lock) {
        memset(out, 0, sizeof(*out));
        return;
    }
    lock();
    *out = g.status;
    unlock();
}

int provision_service_active(void)
{
    provision_status_t status;
    provision_service_get_status(&status);
    return status.active;
}

int provision_service_connected(void)
{
    provision_status_t status;
    provision_service_get_status(&status);
    return !status.active && status.wifi_connected && status.ip[0];
}

const wifi_cfg_t *provision_service_config(void)
{
    if (!g.lock) return NULL;
    lock();
    const wifi_cfg_t *cfg = g.have_config ? &g.config : NULL;
    unlock();
    return cfg;
}

int provision_service_has_config(void)
{
    return provision_service_config() != NULL;
}

int provision_service_wait_connected(uint32_t timeout_ms)
{
    uint32_t start = osKernelGetTickCount();
    while (!provision_service_connected()) {
        uint32_t elapsed = osKernelGetTickCount() - start;
        if (provision_service_stopping() || elapsed >= timeout_ms || !provision_service_has_config()) return -1;
        uint32_t left = timeout_ms - elapsed;
        osDelay(left < 100 ? left : 100);
    }
    return 0;
}

static void service_worker(void *arg);

static int ensure_worker_locked(const char *name)
{
    if (!g.worker_started) {
        const osThreadAttr_t attr = {
            .name = name, .stack_size = 4096, .priority = osPriorityNormal
        };
        g.worker_started = osThreadNew(service_worker, NULL, &attr) != NULL;
    }
    return g.worker_started ? 0 : -1;
}

/* Per-boot jitter plus advancing xorshift state, not a production CSPRNG. */
static void generate_key(char *out, uint32_t now_ms)
{
    static const char alphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
    uint32_t x = g.random_state + now_ms + osKernelGetSysTimerCount();
    x ^= osKernelGetTickCount() + g.device_id;
    if (!x) x = g.random_state ? g.random_state : (osKernelGetSysTimerCount() | 1u);
    for (size_t n = 0; n < 8;) {
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        unsigned byte = x & 255u;
        if (byte < 248u) out[n++] = alphabet[byte % 62u];
    }
    out[8] = 0;
    g.random_state = x;
}

static int begin_locked(uint32_t now_ms, int allow_retry)
{
    if (g.stopping) return -1;
    char key[17] = {0};
    size_t len = strlen(PROV_AP_PASSWORD);
    if (len >= sizeof(key)) return -1;
    if (len) memcpy(key, PROV_AP_PASSWORD, len);
    else generate_key(key, now_ms);
    if (!key[0] || portal_validate_credentials(PROV_AP_SSID, key) ||
        ensure_worker_locked("prov_portal")) {
        memset(key, 0, sizeof(key));
        return -1;
    }
    g.timed_out = g.retry_pending = 0;
    g.allow_retry = allow_retry;
    g.session_start = osKernelGetTickCount();
    g.running = 1;
    memset(&g.status, 0, sizeof(g.status));
    g.status.active = 1;
    g.status.stage = PROV_AP_STARTING;
    strcpy(g.status.ap_ssid, PROV_AP_SSID);
    memcpy(g.status.ap_password, key, sizeof(key));
    memset(key, 0, sizeof(key));
    return 0;
}

void provision_service_tick(uint32_t now_ms)
{
    if (!g.lock || osMutexAcquire(g.lock, 0) != osOK) return;
    if (g.stopping) {
        unlock();
        return;
    }
    check_deadline_locked();
    if (g.retry_pending && !g.status.active && !g.have_config &&
        elapsed(g.retry_start, PROV_REOPEN_DELAY_MS)) {
        g.retry_pending = 0;
        (void)begin_locked(now_ms, 0); /* worker already exists; at most one automatic retry */
    }
    if (!g.status.active && !g.boot_running && g.status.wifi_connected &&
        now_ms - g.last_check_ms >= CHECK_MS) {
        /* These three getters only read flags (internet is currently unknown).
         * Active probes and IP queries belong in the worker, never in tick. */
        if (!wifi_mgr_is_connected()) {
            g.status.wifi_connected = 0;
            g.status.ip[0] = 0;
            g.status.error_code = PORTAL_ERR_NO_IP;
        }
        g.status.internet_ok = g.status.wifi_connected && wifi_mgr_internet_check() > 0;
        g.status.cloud_ok = g.status.wifi_connected && wifi_mgr_cloud_check() > 0;
        g.last_check_ms = now_ms;
    }
    unlock();
}

/* Worker only. Disconnect is a queued BSP operation: submission alone does
 * not prove the link is down. Retain ownership across failure or delayed
 * completion. Neither the shell nor the monitor waits under the mutex. */
static void release_sta(int connected)
{
    if ((connected || wifi_mgr_is_connected()) &&
        (EspWifiStaDisconnect() || wifi_mgr_is_connected())) {
        osDelay(100);
        return;
    }
    lock();
    g.sta_owned = 0;
    unlock();
}

static void drain_sta(void)
{
    release_sta(0);
}

static void wifi_boot(void)
{
    char ip[16] = {0};
    lock();
    if (g.stopping || g.status.active || !g.boot_running) {
        g.boot_running = 0;
        unlock();
        return;
    }
    /* Admission and stop are serialized. The blocking adapter cannot be
     * cancelled, so even a stop just after unlock owns a cleanup fence. */
    g.sta_owned = 1;
    unlock();
    int rc = wifi_mgr_connect(g.config.ssid, g.config.pwd, APP_WIFI_CONNECT_TIMEOUT_MS);
    int up = !rc && !provision_service_stopping() && !wifi_mgr_get_ip(ip, sizeof(ip)) &&
             ip[0] && strcmp(ip, "0.0.0.0");
    lock();
    if (!g.stopping && !g.status.active) {
        g.status.wifi_connected = up;
        g.status.internet_ok = up && wifi_mgr_internet_check() > 0;
        g.status.cloud_ok = up && wifi_mgr_cloud_check() > 0;
        g.status.error_code = up && !g.timed_out ? PORTAL_ERR_NONE : PORTAL_ERR_CONNECT_TIMEOUT;
        if (up) memcpy(g.status.ip, ip, sizeof(ip));
        else g.status.ip[0] = 0;
        g.last_check_ms = osKernelGetTickCount();
    }
    g.boot_running = 0;
    int stopping = g.stopping;
    unlock();
    if (stopping) release_sta(!rc);
}

int provision_service_boot_connect(uint32_t now_ms)
{
    if (!g.lock) return -1;
    lock();
    if (g.stopping || !g.have_config || g.status.active) {
        unlock();
        return -1;
    }
    if (!g.status.wifi_connected && !g.boot_running) {
        g.last_check_ms = now_ms;
        g.boot_running = ensure_worker_locked("wifi_boot") == 0;
        if (!g.boot_running) g.status.error_code = PORTAL_ERR_BUSY;
    }
    int rc = g.boot_running || g.status.wifi_connected ? 0 : -1;
    unlock();
    return rc;
}

/* Use the native lwIP API: do not mix lwIP descriptors with VFS sockets. */
static int socket_timeout(int fd)
{
    struct timeval tv = {0, 100000};
    return lwip_setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) ||
           lwip_setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

static int listen_on_ap(int type, uint16_t port)
{
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = server.address;
    addr.sin_port = htons(port);
    int fd = lwip_socket(AF_INET, type, 0);
    if (fd < 0) return -1;
    int yes = 1;
    if (lwip_setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes)) ||
        socket_timeout(fd) || lwip_bind(fd, (struct sockaddr *)&addr, sizeof(addr)) ||
        (type == SOCK_STREAM && lwip_listen(fd, 2))) {
        lwip_close(fd);
        return -1;
    }
    return fd;
}

static void service_dns(int fd)
{
    struct sockaddr_in peer;
    socklen_t peer_len = sizeof(peer);
    int n = lwip_recvfrom(fd, server.request, 513, MSG_DONTWAIT,
                          (struct sockaddr *)&peer, &peer_len);
    size_t len = 0;
    uint8_t *reply = (uint8_t *)server.response;
    if (n > 0 && running() && portal_dns_response((uint8_t *)server.request, (size_t)n, reply,
                                     512, &len) == 1 && len >= 4) {
        /* portal_dns_response emits one final A record for the default IP. */
        memcpy(reply + len - 4, &server.address, 4);
        (void)lwip_sendto(fd, reply, len, 0, (struct sockaddr *)&peer, peer_len);
    }
}

typedef struct {
    char method[12], path[128];
    size_t length;
} request_t;

static int read_more(int fd, size_t *used, uint32_t start)
{
    if (!running() || *used >= PORTAL_BODY_MAX ||
        osKernelGetTickCount() - start >= HTTP_DEADLINE_MS) return -1;
    char *dst = server.request + *used;
    int n = lwip_recv(fd, dst, PORTAL_BODY_MAX - *used, 0);
    if (n <= 0 || memchr(dst, 0, (size_t)n)) return -1;
    *used += (size_t)n;
    server.request[*used] = 0;
    return 0;
}

static int local_host(const char *value)
{
    size_t n = strlen(server.ap_ip);
    return !strncmp(value, server.ap_ip, n) && (!value[n] || !strcmp(value + n, ":80"));
}

static int parse_headers(char *line, request_t *r)
{
    int have_length = 0;
    int post = !strcmp(r->method, "POST");
    while (*line) {
        char *end = strstr(line, "\r\n");
        if (!end) return -1;
        *end = 0;
        char *value = strchr(line, ':');
        if (!value || value == line) return -1;
        *value++ = 0;
        for (char *s = line; *s; ++s) {
            if ((unsigned char)*s <= 32 || (unsigned char)*s >= 127) return -1;
            if (*s >= 'A' && *s <= 'Z') *s += 'a' - 'A';
        }
        value += strspn(value, " \t");
        if (strpbrk(value, "\r\n") || !strcmp(line, "transfer-encoding")) return -1;
        if (!strcmp(line, "host") && !local_host(value)) {
            if (post) return -1;
            /* Captive probes may request / on a foreign domain. Canonicalize
             * before serving the form so its POST has a local origin. */
            if (!strcmp(r->path, "/")) strcpy(r->path, "/probe");
        }
        if (post && !strcmp(line, "origin") &&
            (strncmp(value, "http://", 7) || !local_host(value + 7))) return -1;
        if (post && !strcmp(line, "content-type") &&
            (strncmp(value, "application/json", 16) || (value[16] && value[16] != ';'))) return -1;
        if (!strcmp(line, "content-length")) {
            if (have_length || *value < '0' || *value > '9') return -1;
            have_length = 1;
            while (*value >= '0' && *value <= '9') {
                r->length = r->length * 10 + (size_t)(*value++ - '0');
                if (r->length > PORTAL_BODY_MAX) return 413;
            }
            if (value[strspn(value, " \t")]) return -1;
        }
        line = end + 2;
    }
    return post && !have_length ? -1 : 0;
}

static int read_request(int fd, request_t *r)
{
    uint32_t start = osKernelGetTickCount();
    size_t used = 0;
    char *end;
    do {
        if (read_more(fd, &used, start)) return -1;
        end = strstr(server.request, "\r\n\r\n");
    } while (!end);
    char *body = end + 4;
    end[2] = 0;
    char *line = strstr(server.request, "\r\n");
    *line = 0;
    char *path = strchr(server.request, ' ');
    if (!path || path == server.request) return -1;
    *path++ = 0;
    char *version = strchr(path, ' ');
    if (!version || *path != '/') return -1;
    *version++ = 0;
    if (strcmp(version, "HTTP/1.0") && strcmp(version, "HTTP/1.1")) return -1;
    if (strlen(server.request) >= sizeof(r->method) || strlen(path) >= sizeof(r->path)) return -1;
    strcpy(r->method, server.request);
    strcpy(r->path, path);
    int rc = parse_headers(line + 2, r);
    if (rc) return rc;
    /* Bound the header block and body separately, reusing the same 2 KiB. */
    used -= (size_t)(body - server.request);
    memmove(server.request, body, used);
    while (used < r->length) {
        if (read_more(fd, &used, start)) return -1;
    }
    return used == r->length ? 0 : -1; /* no pipelining */
}

static int send_response(int fd, size_t length)
{
    uint32_t start = osKernelGetTickCount();
    size_t sent = 0;
    while (sent < length) {
        if (!running() || osKernelGetTickCount() - start >= HTTP_DEADLINE_MS) return -1;
        int n = lwip_send(fd, server.response + sent, length - sent, 0);
        if (n <= 0) return -1;
        sent += (size_t)n;
    }
    return 0;
}

/* Keep redirects consistent with the bound AP address, never with Host. */
static int fix_redirect(size_t *length)
{
    char *ip = strstr(server.response, "Location: http://" DEFAULT_AP_IP "/");
    if (!ip) return -1;
    ip += sizeof("Location: http://") - 1;
    size_t from = sizeof(DEFAULT_AP_IP) - 1, to = strlen(server.ap_ip);
    if (*length - from + to >= sizeof(server.response)) return -1;
    memmove(ip + to, ip + from, strlen(ip + from) + 1);
    memcpy(ip, server.ap_ip, to);
    *length = *length - from + to;
    return 0;
}

static void refresh_scan(portal_ctx_t *p)
{
    portal_ap_t aps[PORTAL_AP_MAX];
    size_t count = 0;
    if (wifi_mgr_scan(aps, PORTAL_AP_MAX, &count)) count = 0;
    for (size_t i = 1; i < count; ++i) {
        portal_ap_t ap = aps[i];
        size_t j = i;
        while (j && aps[j - 1].rssi < ap.rssi) {
            aps[j] = aps[j - 1];
            --j;
        }
        aps[j] = ap;
    }
    portal_set_scan_result(p, aps, count, osKernelGetTickCount());
}

static void handle_client(int fd)
{
    request_t r = {0};
    if (socket_timeout(fd)) return;
    int rc = read_request(fd, &r);
    if (rc == 413) {
        strcpy(server.response, "HTTP/1.1 413 Payload Too Large\r\nConnection: close\r\n\r\n");
        (void)send_response(fd, strlen(server.response));
    }
    if (rc || !running()) return;
    portal_ctx_t *p = &server.portal;
    prov_ctx_t *m = &server.prov;
    uint32_t now = osKernelGetTickCount();
    if (!strcmp(r.method, "GET") && !strcmp(r.path, "/scan") && portal_scan_due(p, now) &&
        (m->stage == PROV_PORTAL || (m->stage == PROV_FAILED &&
         m->ops.sta_is_connected(m->ops.ctx) != 0))) {
        if (running()) refresh_scan(p);
        now = osKernelGetTickCount();
    }
    /* During the final grace period /status stays readable but no new jobs. */
    if (m->stage == PROV_DONE && !strcmp(r.method, "POST")) p->trial_stage = 1;
    int html;
    size_t length = 0;
    int code = portal_handle(p, r.method, r.path, server.request, r.length, now,
                             server.response, sizeof(server.response), &length, &html);
    int sent = code > 0 && (code != 302 || !fix_redirect(&length)) &&
               !send_response(fd, length);
    if (sent && (code == 200 || code == 202)) {
        now = osKernelGetTickCount();
        prov_activity(m, now);
        if (m->stage == PROV_DONE && !strcmp(r.path, "/status")) server.done_replied = 1;
    }
    if (p->trial_pending) {
        /* Never switch networks before the complete 202 has been sent. */
        if (sent && code == 202 && running()) {
            (void)prov_submit(m, p->trial_ssid, p->trial_pwd, now);
        }
        memset(p->trial_pwd, 0, sizeof(p->trial_pwd));
        p->trial_pending = 0;
    }
}

static void publish_state(void)
{
    prov_ctx_t *m = &server.prov;
    portal_ctx_t *p = &server.portal;
    switch (m->stage) {
    case PROV_TRIAL_CONNECT:
    case PROV_PERSIST:
    case PROV_NFC_UPDATE: p->trial_stage = 1; break;
    case PROV_DONE: p->trial_stage = 2; break;
    case PROV_FAILED: p->trial_stage = 3; break;
    default: p->trial_stage = 0; break;
    }
    p->trial_error = m->error_code;
    p->wifi_connected = m->wifi_connected;
    p->internet_ok = m->internet_ok;
    p->cloud_ok = m->cloud_ok;
    memcpy(p->ip, m->ip, sizeof(p->ip));
    lock();
    if (!g.stopping) {
        g.status.stage = m->stage;
        g.status.error_code = m->error_code;
        g.status.wifi_connected = m->wifi_connected;
        g.status.internet_ok = m->internet_ok;
        g.status.cloud_ok = m->cloud_ok;
        memcpy(g.status.ip, m->ip, sizeof(g.status.ip));
        if (m->stage == PROV_DONE) g.last_check_ms = m->last_check_ms;
    }
    /* A save admitted before stop may have committed; retain it for re-init. */
    if (m->stage == PROV_NFC_UPDATE) {
        g.config = m->current_cfg;
        g.have_config = m->has_valid_cfg;
    }
    unlock();
}

static void run_portal(void)
{
    prov_ctx_t *m = &server.prov;
    int tcp = -1, dns = -1;
    while (running()) {
        uint32_t now = osKernelGetTickCount();
        if ((m->stage == PROV_PORTAL || m->stage == PROV_FAILED) &&
            now - m->last_activity_ms >= m->portal_idle_ms) {
            lock();
            g.timed_out = 1;
            g.running = 0;
            clear_ap_locked();
            unlock();
            break;
        }
        /* Only the trial stage dispatches a new STA job. Its adapter is a
         * nonblocking queue operation; serialize admission with stop. Never
         * hold this lock across flash, NFC, socket or blocking radio I/O. */
        if (m->stage == PROV_TRIAL_CONNECT) {
            lock();
            check_deadline_locked();
            if (!g.stopping && g.running) prov_tick(m, now);
            unlock();
        } else if (running()) {
            prov_tick(m, now);
        }
        publish_state();
        if (!running()) break;
        if (!m->ap_active || (m->ap_closing && (m->stage != PROV_DONE ||
            server.done_replied || now - m->stage_started_ms >= DONE_GRACE_MS))) break;
        if (m->stage == PROV_AP_STARTING) {
            osDelay(50);
            continue;
        }
        if (tcp < 0) {
            if (wifi_mgr_ap_ip(server.ap_ip, sizeof(server.ap_ip))) {
                strcpy(server.ap_ip, DEFAULT_AP_IP);
            }
            if (!running()) break;
            server.address = inet_addr(server.ap_ip);
            if (server.address != INADDR_ANY && server.address != INADDR_NONE) {
                tcp = listen_on_ap(SOCK_STREAM, 80);
            }
            if (tcp < 0) {
                if (now - m->stage_started_ms >= m->ap_timeout_ms) {
                    printf("[PROV] HTTP listen failed\r\n");
                    m->error_code = PORTAL_ERR_BUSY;
                    break;
                }
                osDelay(100);
                continue;
            }
            lock();
            if (g.running) strcpy(g.status.ap_ip, server.ap_ip);
            unlock();
            if (!running()) break;
            dns = listen_on_ap(SOCK_DGRAM, 53);
            esp_ap_info info = {0};
            if (!running()) break;
            if (!EspWifiApGetInfo(&info) && (info.mac[3] | info.mac[4] | info.mac[5])) {
                lock();
                g.device_id = ((uint32_t)info.mac[3] << 16) | ((uint32_t)info.mac[4] << 8) | info.mac[5];
                unlock();
            }
            if (dns < 0) printf("[PROV] DNS unavailable; use manual URL\r\n");
            printf("[PROV] http://%s/\r\n", server.ap_ip);
        }
        if (!running()) break;
        int client = lwip_accept(tcp, NULL, NULL);
        if (client >= 0) {
            if (running()) handle_client(client);
            memset(server.request, 0, sizeof(server.request));
            lwip_close(client);
        }
        if (dns >= 0 && running()) service_dns(dns);
    }
    if (tcp >= 0) lwip_close(tcp);
    if (dns >= 0) lwip_close(dns);
}

static void portal_task(void)
{
    prov_ctx_t *m = &server.prov;
    server.done_replied = 0;
    int setup_written = 0;
    int error = PORTAL_ERR_NONE;
    if (running()) {
        /* No disconnect operation is exported by wifi_manager. Do this only
         * after the old STA owner has relinquished the ESP. */
        if (wifi_mgr_is_connected() && running() && EspWifiStaDisconnect()) {
            error = PORTAL_ERR_BUSY;
        } else {
            uint32_t now = osKernelGetTickCount();
            portal_init(&server.portal, now, PROV_PORTAL_IDLE_MS);
            lock();
            check_deadline_locked();
            /* ap_open only enqueues a radio job; no check/dispatch gap. */
            int rc = -PORTAL_ERR_BUSY;
            if (!g.stopping && g.running) {
                g.sta_owned = 1;
                rc = prov_enter(m, now, PROV_AP_SSID, g.status.ap_password);
            }
            unlock();
            if (rc) error = -rc;
            else if (running()) {
                setup_written = !write_setup();
                if (running()) run_portal();
                error = m->error_code;
            }
        }
    }

    /* Transfer cleanup to the worker without releasing ownership of the radio. */
    m->error_code = error;
    server.done_replied = 1;
    server.setup_written = setup_written;
    server.close_start = osKernelGetTickCount();
    server.close_warned = 0;
    memset(&server.portal, 0, sizeof(server.portal));
    memset(server.ap_ip, 0, sizeof(server.ap_ip));
    memset(m->ap_password, 0, sizeof(m->ap_password));
    memset(m->trial_pwd, 0, sizeof(m->trial_pwd));
    lock();
    g.closing = 1;
    g.running = g.boot_running = g.retry_pending = 0;
    clear_ap_locked();
    unlock();
}

/* One attempt per dispatch. The adapter suppresses duplicate in-flight CLOSE
 * jobs and acknowledges the completed job on the following poll. */
static void finish_portal(void)
{
    prov_ctx_t *m = &server.prov;
    int committed = m->stage == PROV_DONE || m->stage == PROV_NFC_UPDATE;
    int restored = m->stage == PROV_DONE;
    if (prov_exit(m)) {
        if (!server.close_warned && elapsed(server.close_start, CLOSE_LIMIT_MS)) {
            server.close_warned = 1;
            lock();
            g.status.stage = PROV_FAILED;
            g.status.error_code = PORTAL_ERR_BUSY;
            unlock();
            printf("[PROV] AP close busy; retaining radio and retrying\r\n");
        }
        osDelay(100);
        return;
    }
    if (provision_service_stopping()) {
        /* CLOSE is serialized behind any OPEN/TRIAL in the adapter. Drain
         * even a committed or late link; never reconnect on shutdown. */
        if (wifi_mgr_ap_is_open() && (wifi_mgr_ap_close() || wifi_mgr_ap_is_open())) {
            osDelay(100);
            return;
        }
        drain_sta();
    } else {
        if (committed && !wifi_mgr_is_connected()) committed = 0;
        /* A cancelled trial or failed save must not leave an unowned STA link. */
        if (!m->has_valid_cfg && wifi_mgr_is_connected()) (void)EspWifiStaDisconnect();
        if (server.setup_written && !restored && m->has_valid_cfg) (void)write_console(NULL);
    }
    lock();
    g.closing = 0;
    if (g.stopping || !committed) memset(&g.status, 0, sizeof(g.status));
    g.status.stage = PROV_IDLE;
    g.status.active = 0;
    g.status.ap_ssid[0] = 0;
    if (!g.stopping) {
        g.status.error_code = g.timed_out && !committed ? PORTAL_ERR_CONNECT_TIMEOUT : m->error_code;
        g.retry_pending = g.timed_out && g.allow_retry && !g.have_config;
        g.retry_start = osKernelGetTickCount();
        g.boot_running = g.have_config && !committed;
    }
    unlock();
}

/* First boot or portal launch creates this task once. No task creation, NFC
 * writes or radio calls on the monitor signoff path. The worker owns all jobs. */
static void service_worker(void *arg)
{
    (void)arg;
    for (;;) {
        lock();
        void (*job)(void) = NULL;
        if (g.closing) job = finish_portal; /* Drain CLOSE even after stop timed out. */
        else if (g.stopping && g.sta_owned) job = drain_sta; /* idle link or late stop */
        else if (!g.stopping && !g.restoring) {
            if (g.signoff_pending) job = signoff;
            else if (g.status.active) job = portal_task;
            else if (g.boot_running) job = wifi_boot;
        }
        g.worker_busy = job != NULL;
        unlock();
        if (!job) {
            osDelay(20);
            continue;
        }
        job();
        lock();
        g.worker_busy = 0;
        if (g.stopping && !g.closing) g.status.active = 0;
        unlock();
    }
}

int provision_service_start(uint32_t now_ms)
{
    if (!g.lock) return -1;
    lock();
    int rc = g.stopping ? -1 : (g.status.active ? (g.running ? 0 : -1) : begin_locked(now_ms, 1));
    unlock();
    return rc;
}

void provision_service_stop(void)
{
    if (!g.lock) return;
    lock();
    g.stopping = 1;
    g.running = g.allow_retry = g.retry_pending = g.boot_running = 0;
    g.signoff_pending = g.signoff_result = 0;
    clear_ap_locked();
    /* Cancel a queued but unstarted portal. Active I/O retains ownership
     * until the worker returns and any AP CLOSE has been acknowledged. */
    if (!g.worker_busy && !g.closing) g.status.active = 0;
    g.status.wifi_connected = g.status.internet_ok = g.status.cloud_ok = 0;
    g.status.ip[0] = 0;
    unlock();
    uint32_t start = osKernelGetTickCount();
    while (!provision_service_stop_complete() && !elapsed(start, CLOSE_LIMIT_MS)) osDelay(20);
}
