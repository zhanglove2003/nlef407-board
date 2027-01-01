#include "provisioning.h"

#include <string.h>

const char *prov_stage_name(prov_stage_t st)
{
    static const char *const names[] = {
        "idle", "ap_starting", "portal", "trial_connect", "persist", "nfc_update", "done", "failed"
    };
    return (unsigned)st < sizeof(names) / sizeof(names[0]) ? names[st] : "unknown";
}

static void transition(prov_ctx_t *p, prov_stage_t stage, uint32_t now)
{
    p->stage = stage;
    p->stage_started_ms = now;
}

static int fail(prov_ctx_t *p, int code, uint32_t now)
{
    p->error_code = code;
    memset(p->trial_pwd, 0, sizeof(p->trial_pwd));
    transition(p, PROV_FAILED, now);
    p->last_activity_ms = now;
    return -code;
}

void prov_init(prov_ctx_t *p, const prov_ops_t *ops, uint32_t now_ms)
{
    memset(p, 0, sizeof(*p));
    if (ops) p->ops = *ops;
    transition(p, PROV_IDLE, now_ms);
    p->portal_idle_ms = 600000;
    p->trial_timeout_ms = 15000;
    p->ap_timeout_ms = 5000;
    wifi_cfg_t cfg = {0};
    if (p->ops.cfg_load && !p->ops.cfg_load(p->ops.ctx, &cfg) &&
        !portal_validate_credentials(cfg.ssid, cfg.pwd)) {
        p->current_cfg = cfg;
        p->has_valid_cfg = 1;
    }
}

void prov_activity(prov_ctx_t *p, uint32_t now_ms)
{
    p->last_activity_ms = now_ms;
}

int prov_enter(prov_ctx_t *p, uint32_t now_ms, const char *ap_ssid, const char *ap_pwd)
{
    if (!p || portal_validate_credentials(ap_ssid, ap_pwd) || strlen(ap_pwd) > 16)
        return -PORTAL_ERR_INVALID_INPUT;
    if (p->ap_closing || (p->stage != PROV_IDLE && p->stage != PROV_DONE && p->stage != PROV_FAILED))
        return -PORTAL_ERR_BUSY;
    if (p->ap_active && (strcmp(ap_ssid, p->ap_ssid) || strcmp(ap_pwd, p->ap_password)))
        return -PORTAL_ERR_BUSY;
    memmove(p->ap_ssid, ap_ssid, strlen(ap_ssid) + 1);
    memmove(p->ap_password, ap_pwd, strlen(ap_pwd) + 1);
    p->wifi_connected = p->internet_ok = p->cloud_ok = p->error_code = p->nfc_failed = 0;
    p->ip[0] = 0;
    transition(p, PROV_AP_STARTING, now_ms);
    p->last_activity_ms = now_ms;
    int rc = 0;
    if (!p->ap_active) {
        rc = p->ops.ap_open ? p->ops.ap_open(p->ops.ctx, p->ap_ssid, p->ap_password) : -1;
        if (rc < 0) return fail(p, PORTAL_ERR_BUSY, now_ms);
        p->ap_active = 1;
    }
    if (!rc) transition(p, PROV_PORTAL, now_ms);
    return 0;
}

int prov_submit(prov_ctx_t *p, const char *ssid, const char *pwd, uint32_t now_ms)
{
    if (!p || portal_validate_credentials(ssid, pwd)) return -PORTAL_ERR_INVALID_INPUT;
    if (p->ap_closing || (p->stage != PROV_PORTAL && !(p->stage == PROV_FAILED && p->ap_active)))
        return -PORTAL_ERR_BUSY;
    memmove(p->trial_ssid, ssid, strlen(ssid) + 1);
    memmove(p->trial_pwd, pwd, strlen(pwd) + 1);
    p->trial_started = p->error_code = p->wifi_connected = 0;
    p->internet_ok = p->cloud_ok = p->nfc_failed = 0;
    p->ip[0] = 0;
    transition(p, PROV_TRIAL_CONNECT, now_ms);
    return 0;
}

static int close_ap(prov_ctx_t *p)
{
    if (p->ap_active && p->ops.ap_close && p->ops.ap_close(p->ops.ctx)) {
        p->ap_closing = 1;
        return -PORTAL_ERR_BUSY;
    }
    p->ap_active = p->ap_closing = 0;
    memset(p->ap_password, 0, sizeof(p->ap_password));
    return 0;
}

int prov_exit(prov_ctx_t *p)
{
    if (!p || close_ap(p)) return -PORTAL_ERR_BUSY;
    memset(p->trial_pwd, 0, sizeof(p->trial_pwd));
    p->stage = PROV_IDLE;
    return 0;
}

static void trial(prov_ctx_t *p, uint32_t now)
{
    const prov_ops_t *ops = &p->ops;
    if (now - p->stage_started_ms >= p->trial_timeout_ms) {
        fail(p, PORTAL_ERR_CONNECT_TIMEOUT, now);
        return;
    }
    if (!p->trial_started) {
        p->trial_started = 1;
        int rc = ops->sta_connect ? ops->sta_connect(ops->ctx, p->trial_ssid, p->trial_pwd) : -1;
        if (rc) {
            if (rc == -PORTAL_ERR_BUSY) fail(p, PORTAL_ERR_BUSY, now);
            else fail(p, rc == -PORTAL_ERR_AUTH_FAILED ? PORTAL_ERR_AUTH_FAILED : PORTAL_ERR_CONNECT_TIMEOUT, now);
            return;
        }
    }
    int linked = ops->sta_is_connected ? ops->sta_is_connected(ops->ctx) : 0;
    if (linked < 0) {
        fail(p, linked == -PORTAL_ERR_AUTH_FAILED ? PORTAL_ERR_AUTH_FAILED : PORTAL_ERR_CONNECT_TIMEOUT, now);
        return;
    }
    char ip[16] = {0};
    if (linked && ops->sta_get_ip && !ops->sta_get_ip(ops->ctx, ip, sizeof(ip)) &&
        ip[0] && !ip[15] && strcmp(ip, "0.0.0.0")) {
        memcpy(p->ip, ip, sizeof(ip));
        p->wifi_connected = 1;
        transition(p, PROV_PERSIST, now);
    }
}

static void persist(prov_ctx_t *p, uint32_t now)
{
    wifi_cfg_t cfg = {0};
    strcpy(cfg.ssid, p->trial_ssid);
    strcpy(cfg.pwd, p->trial_pwd);
    cfg.flags = p->current_cfg.flags;
    cfg.seq = p->current_cfg.seq + 1;
    if (!p->ops.cfg_save || p->ops.cfg_save(p->ops.ctx, &cfg)) {
        fail(p, PORTAL_ERR_BUSY, now);
        return;
    }
    p->current_cfg = cfg;
    p->has_valid_cfg = 1;
    memset(p->trial_pwd, 0, sizeof(p->trial_pwd));
    transition(p, PROV_NFC_UPDATE, now);
}

void prov_tick(prov_ctx_t *p, uint32_t now_ms)
{
    const prov_ops_t *ops = &p->ops;
    switch (p->stage) {
    case PROV_AP_STARTING: {
        int ready = ops->ap_is_open ? ops->ap_is_open(ops->ctx) : 0;
        if (ready > 0) {
            transition(p, PROV_PORTAL, now_ms);
            p->last_activity_ms = now_ms;
        } else if (ready < 0 || now_ms - p->stage_started_ms >= p->ap_timeout_ms) {
            (void)close_ap(p);
            fail(p, PORTAL_ERR_BUSY, now_ms);
        }
        break;
    }
    case PROV_PORTAL:
    case PROV_FAILED:
        if (p->ap_active && now_ms - p->last_activity_ms >= p->portal_idle_ms) (void)prov_exit(p);
        else if (p->ap_closing) (void)close_ap(p);
        break;
    case PROV_TRIAL_CONNECT:
        trial(p, now_ms);
        break;
    case PROV_PERSIST:
        persist(p, now_ms);
        break;
    case PROV_NFC_UPDATE:
        p->nfc_failed = !ops->nfc_write_console || ops->nfc_write_console(ops->ctx) != 0;
        transition(p, PROV_DONE, now_ms);
        (void)close_ap(p);
        p->last_check_ms = now_ms - 5000u;
        break;
    case PROV_DONE:
        if (p->ap_active) (void)close_ap(p);
        if (now_ms - p->last_check_ms >= 5000u) {
            p->internet_ok = ops->internet_check && ops->internet_check(ops->ctx) > 0;
            p->cloud_ok = ops->cloud_check && ops->cloud_check(ops->ctx) > 0;
            p->last_check_ms = now_ms;
        }
        break;
    default:
        break;
    }
}
