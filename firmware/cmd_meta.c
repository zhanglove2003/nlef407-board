#include "cmd_meta.h"

#include <math.h>
#include <string.h>

/* 只接收契约规定的 ASCII 字节，不随 locale 变化，也不截断过长的 ID。 */
static int valid_id(const char *s, int allow_dot)
{
    int i;

    if (s == NULL || s[0] == '\0') {
        return 0;
    }
    for (i = 0; s[i] != '\0'; i++) {
        char ch = s[i];
        if (i == CMD_ID_MAX_LEN || !((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '_' || ch == '-' || (allow_dot && ch == '.'))) {
            return 0;
        }
    }
    return 1;
}

int cmd_meta_valid_id(const char *s)
{
    return valid_id(s, 0);
}

int cmd_meta_valid_track_id(const char *s)
{
    return valid_id(s, 1);
}

int cmd_meta_valid_ttl(int ttl)
{
    return ttl >= 1000 && ttl <= 60000;
}

int cmd_meta_valid_manual_timeout(int ms)
{
    return ms >= 0 && ms <= 600000;
}

int cmd_meta_valid_volume(int v)
{
    return v >= 0 && v <= 100;
}

int cmd_meta_valid_music(int m)
{
    return m >= 0 && m <= 3;
}

int cmd_meta_valid_temp(double v)
{
    return isfinite(v) && v >= -40.0 && v <= 125.0;
}

int cmd_meta_valid_tilt(double v)
{
    return isfinite(v) && v >= 5.0 && v <= 90.0;
}

int cmd_meta_deadline_passed(uint32_t now_ms, uint32_t start_ms, uint32_t ttl_ms)
{
    return (int32_t)(now_ms - (start_ms + ttl_ms)) >= 0;
}

uint32_t cmd_meta_remaining(uint32_t now_ms, uint32_t start_ms, uint32_t ttl_ms)
{
    return cmd_meta_deadline_passed(now_ms, start_ms, ttl_ms) ? 0 : start_ms + ttl_ms - now_ms;
}

void cmd_dedup_init(cmd_dedup_t *d)
{
    if (d != NULL) {
        memset(d, 0, sizeof(*d));
    }
}

/* next 永远指向下一写位；按接收顺序从最老一项开始淘汰。 */
static int dedup_add(cmd_dedup_t *d, const char *cmd_id, uint32_t now_ms, int force)
{
    int i;
    int oldest;

    if (d == NULL || !cmd_meta_valid_id(cmd_id)) {
        return CMD_ERR_ARG;
    }
    oldest = (d->next + CMD_DEDUP_SLOTS - d->count) % CMD_DEDUP_SLOTS;
    while (d->count && now_ms - d->ts[oldest] >= CMD_DEDUP_WINDOW_MS) {
        d->count--;
        oldest = (oldest + 1) % CMD_DEDUP_SLOTS;
    }
    if (!force) {
        for (i = 0; i < d->count; i++) {
            if (strcmp(d->ids[(oldest + i) % CMD_DEDUP_SLOTS], cmd_id) == 0) {
                return 1;
            }
        }
    }
    memmove(d->ids[d->next], cmd_id, strlen(cmd_id) + 1);
    d->ts[d->next] = now_ms;
    d->next = (d->next + 1) % CMD_DEDUP_SLOTS;
    if (d->count < CMD_DEDUP_SLOTS) {
        d->count++;
    }
    return CMD_OK;
}

int cmd_dedup_check(cmd_dedup_t *d, const char *cmd_id, uint32_t now_ms)
{
    if (cmd_id == NULL || cmd_id[0] == '\0') {
        return CMD_OK;
    }
    return dedup_add(d, cmd_id, now_ms, 0);
}

int cmd_dedup_force_add(cmd_dedup_t *d, const char *cmd_id, uint32_t now_ms)
{
    return dedup_add(d, cmd_id, now_ms, 1);
}

void cmd_meta_reset(cmd_meta_t *c)
{
    if (c != NULL) {
        memset(c, 0, sizeof(*c));
        c->ttl_ms = CMD_DEFAULT_TTL_MS;
    }
}

int cmd_meta_has_action(const cmd_meta_t *c)
{
    return c != NULL && (c->has_lock || c->has_buzzer || c->has_temp_max || c->has_temp_min ||
        c->has_tilt_max || c->has_led || c->has_fan || c->has_music || c->has_volume);
}

int cmd_meta_valid_cloud_action(const cmd_meta_t *c)
{
    return cmd_meta_has_action(c) && cmd_meta_valid_id(c->cmd_id);
}

int cmd_meta_validate_thresholds(const cmd_meta_t *c, double cur_min, double cur_max, double cur_tilt,
                                 double *out_min, double *out_max, double *out_tilt)
{
    double min = c && c->has_temp_min ? c->temp_min : cur_min;
    double max = c && c->has_temp_max ? c->temp_max : cur_max;
    double tilt = c && c->has_tilt_max ? c->tilt_max : cur_tilt;
    int valid = c && cmd_meta_valid_temp(min) && cmd_meta_valid_temp(max) && min < max && cmd_meta_valid_tilt(tilt);

    if (out_min == NULL || out_max == NULL || out_tilt == NULL) {
        return CMD_ERR_ARG;
    }
    *out_min = valid ? min : cur_min;
    *out_max = valid ? max : cur_max;
    *out_tilt = valid ? tilt : cur_tilt;
    return valid ? CMD_OK : CMD_ERR_ARG;
}

void cmd_ack_set(cmd_ack_t *a, const char *cmd_id, int result, int reason)
{
    if (a == NULL) {
        return;
    }
    if (cmd_meta_valid_id(cmd_id)) {
        memmove(a->cmd_id, cmd_id, strlen(cmd_id) + 1);
    } else {
        a->cmd_id[0] = '\0';
    }
    a->result = (uint8_t)result;
    a->reason = (uint8_t)reason;
}
