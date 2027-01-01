#ifndef PORTAL_H
#define PORTAL_H

#include "config_store.h"

#define PORTAL_SCAN_INTERVAL_MS 5000u
#define PORTAL_BODY_MAX 2048u
#define PORTAL_AP_MAX 16

typedef struct {
    char ssid[CFG_SSID_MAX + 1];
    int8_t rssi;
    uint8_t auth;
    uint8_t channel;
} portal_ap_t;

typedef enum {
    PORTAL_ERR_NONE = 0, PORTAL_ERR_INVALID_INPUT, PORTAL_ERR_NOT_FOUND,
    PORTAL_ERR_CONNECT_TIMEOUT, PORTAL_ERR_AUTH_FAILED, PORTAL_ERR_NO_IP,
    PORTAL_ERR_BUSY, PORTAL_ERR_RATE_LIMITED
} portal_err_t;

typedef struct {
    portal_ap_t aps[PORTAL_AP_MAX];
    size_t ap_count;
    uint32_t last_scan_ms;
    int have_scan;
    int trial_pending;
    char trial_ssid[CFG_SSID_MAX + 1];
    int trial_stage; /* 0 none, 1 trial_connect, 2 connected, 3 failed */
    int trial_error;
    char ip[16];
    int wifi_connected, internet_ok, cloud_ok;
    uint32_t last_activity_ms, session_timeout_ms;
    char ap_password[17];
    char trial_pwd[CFG_PWD_MAX + 1]; /* Clear after handing off to prov_submit. */
    uint32_t job_id;
} portal_ctx_t;

void portal_init(portal_ctx_t *p, uint32_t now_ms, uint32_t session_timeout_ms);
int portal_validate_credentials(const char *ssid, const char *pwd);
/* Returns HTTP status or negative on output/argument error. resp includes headers and NUL;
 * resp_len counts wire bytes, excluding NUL. Use >= 4608 bytes for worst-case escaped scans. */
int portal_handle(portal_ctx_t *p, const char *method, const char *path, const char *body,
                  size_t body_len, uint32_t now_ms, char *resp, size_t resp_cap,
                  size_t *resp_len, int *is_html);
/* Check before starting hardware scans. Injected results inside the window are ignored. */
int portal_scan_due(const portal_ctx_t *p, uint32_t now_ms);
void portal_set_scan_result(portal_ctx_t *p, const portal_ap_t *aps, size_t n, uint32_t now_ms);
/* 1 = one IPv4 answer, 0 = unsupported, -1 = malformed or too little space. */
int portal_dns_response(const uint8_t *query, size_t len, uint8_t *out, size_t cap, size_t *out_len);
int portal_session_expired(const portal_ctx_t *p, uint32_t now_ms);

#endif /* PORTAL_H */
