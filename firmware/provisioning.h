#ifndef PROVISIONING_H
#define PROVISIONING_H

#include "portal.h"

typedef enum {
    PROV_IDLE = 0, PROV_AP_STARTING, PROV_PORTAL, PROV_TRIAL_CONNECT,
    PROV_PERSIST, PROV_NFC_UPDATE, PROV_DONE, PROV_FAILED
} prov_stage_t;

/* Operations return 0 on success, except predicates/checks (>0 = yes).
 * AP open may return +1 for pending. sta_connect is a single, nonblocking start;
 * a later negative sta_is_connected aborts the trial. Serialize all prov_* calls. */
typedef struct {
    int (*ap_open)(void *ctx, const char *ssid, const char *pwd);
    int (*ap_close)(void *ctx);
    int (*ap_is_open)(void *ctx);
    int (*scan_start)(void *ctx);
    int (*scan_results)(void *ctx, portal_ap_t *out, size_t cap, size_t *n);
    int (*sta_connect)(void *ctx, const char *ssid, const char *pwd);
    int (*sta_get_ip)(void *ctx, char *ip_out, size_t cap);
    int (*sta_is_connected)(void *ctx);
    int (*internet_check)(void *ctx);
    int (*cloud_check)(void *ctx);
    int (*cfg_load)(void *ctx, wifi_cfg_t *out);
    int (*cfg_save)(void *ctx, const wifi_cfg_t *cfg);
    int (*nfc_write_console)(void *ctx);
    void *ctx;
} prov_ops_t;

typedef struct {
    prov_stage_t stage;
    int error_code, wifi_connected, internet_ok, cloud_ok;
    char ip[16], ap_ssid[33], ap_password[17];
    char trial_ssid[CFG_SSID_MAX + 1], trial_pwd[CFG_PWD_MAX + 1];
    uint32_t stage_started_ms, portal_idle_ms, trial_timeout_ms, ap_timeout_ms;
    int has_valid_cfg;
    wifi_cfg_t current_cfg;
    prov_ops_t ops;
    int trial_started, ap_active, ap_closing, nfc_failed;
    uint32_t last_activity_ms, last_check_ms;
} prov_ctx_t;

void prov_init(prov_ctx_t *p, const prov_ops_t *ops, uint32_t now_ms);
/* Caller supplies per-session AP credentials. No fixed fallback secrets. */
int prov_enter(prov_ctx_t *p, uint32_t now_ms, const char *ap_ssid, const char *ap_pwd);
int prov_submit(prov_ctx_t *p, const char *ssid, const char *pwd, uint32_t now_ms);
/* Copy portal.last_activity_ms here on each accepted HTTP request. */
void prov_activity(prov_ctx_t *p, uint32_t now_ms);
void prov_tick(prov_ctx_t *p, uint32_t now_ms);
int prov_exit(prov_ctx_t *p);
const char *prov_stage_name(prov_stage_t st);

#endif /* PROVISIONING_H */
