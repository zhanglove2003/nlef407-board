#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include "provisioning.h"

/* Board adapter: singleton. Initialize from a task after the board drivers start.
 * Serialize direct WiFi calls (including MQTT reconnects and scans) against provisioning.
 * The ESP driver logs credentials in plaintext; disable its debug output before deployment.
 * AP+STA coexistence, AP DHCP/DNS and EEPROM hardware are UNTESTED.
 *
 * Vendor sources: nlef407/liteos_m/drivers/wifi/src/esp_device.c,
 * include/esp_device.h:63-64 (DISCONNECTED=0, CONNECTED=1), :85-103 (IPv4 byte arrays).
 * Commands return 0 on success, negative on error; predicates return 1 or 0.
 * Direct vendor operations can block: never call them from prov_tick or monitor ISR. */

/* 0 = initialized (possibly no record); negative = I/O or RTOS failure. */
int wifi_mgr_init(void);
const wifi_cfg_t *wifi_mgr_config(void); /* NULL if no valid saved configuration */
int wifi_mgr_has_config(void);

/* Disconnect queues command (214-217); Connect 190-210 waits up to 50 x 100 ticks.
 * Success requires association and nonzero IPv4. Timeout cannot interrupt a vendor call. */
int wifi_mgr_connect(const char *ssid, const char *pwd, uint32_t timeout_ms);
int wifi_mgr_is_connected(void); /* 269-271: STA status == ESP_WIFI_CONNECTED */
int wifi_mgr_get_ip(char *out, size_t cap); /* 221-243: GetConnectInfo returns 0/-1 */
/* 152-156: start returns 0; 167-186: results internally poll 10 x 100 ticks,
 * return 0/-1, NOT a count. channel is unknown (0) on this SDK, see 177-180. */
int wifi_mgr_scan(portal_ap_t *out, size_t cap, size_t *n);
int wifi_mgr_ap_open(const char *ssid, const char *pwd); /* 323-341: 0/-1, pwd must not be NULL */
int wifi_mgr_ap_close(void); /* 345-354: 0/-1 */
int wifi_mgr_ap_is_open(void); /* 358-360: AP status == ESP_WIFI_CONNECTED */
int wifi_mgr_ap_ip(char *out, size_t cap); /* 364-386: GetInfo returns 0/-1 */
int wifi_mgr_internet_check(void); /* -1 = unknown, active probe not implemented */
int wifi_mgr_cloud_check(void); /* 1 = MQTT connected, 0 = offline */

/* AT24C02: 0 success, negative on bounds/transaction error. ctx unused. */
int wifi_mgr_cfg_io_read(void *ctx, uint16_t addr, uint8_t *buf, size_t len);
int wifi_mgr_cfg_io_write(void *ctx, uint16_t addr, const uint8_t *buf, size_t len);

/* AP start/close and STA trial run on a worker. Tick only polls its snapshot;
 * EEPROM save uses short per-page write delays. Call scan functions outside tick.
 * Keep ticking DONE to observe AP shutdown. Replace ops->nfc_write_console after
 * filling: the default returns -1. The injected hook must finish within one second. */
void wifi_mgr_fill_prov_ops(prov_ops_t *ops, void *ctx);

#endif /* WIFI_MANAGER_H */
