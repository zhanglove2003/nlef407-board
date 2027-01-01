#include "device_ctrl.h"

#include <string.h>

#include "cmd_meta.h"

static void clear_lease(device_ctrl_t *c)
{
    c->manual_active = 0;
    c->manual_led = -1;
    c->manual_fan = -1;
    c->lease_deadline_ms = 0;
}

static void resolve_outputs(device_ctrl_t *c)
{
    int manual = c->manual_active && !c->alarm_active;

    c->led_out = manual && c->manual_led >= 0 ? c->manual_led : c->default_led;
    c->fan_out = manual && c->manual_fan >= 0 ? c->manual_fan : c->default_fan;
}

void device_ctrl_init(device_ctrl_t *c, uint32_t boot_id, uint32_t now_ms)
{
    (void)now_ms;
    if (c == NULL) {
        return;
    }
    memset(c, 0, sizeof(*c));
    clear_lease(c);
    c->boot_id = boot_id;
    c->music_volume = 80;
    c->manual_timeout_ms = DEVICE_CTRL_DEFAULT_TIMEOUT_MS;
}

void device_ctrl_sync_defaults(device_ctrl_t *c, int lock_state, int alarm_active, int default_led, int default_fan)
{
    if (c == NULL) {
        return;
    }
    c->lock_state = lock_state;
    c->alarm_active = !!alarm_active;
    c->default_led = !!default_led;
    c->default_fan = !!default_fan;
    if (c->alarm_active) {
        clear_lease(c); /* 报警结束也不恢复被抢占的租约 */
    }
    resolve_outputs(c);
}

int device_ctrl_tick(device_ctrl_t *c, uint32_t now_ms)
{
    int expired;

    if (c == NULL) {
        return 0;
    }
    expired = c->manual_active && (int32_t)(now_ms - c->lease_deadline_ms) >= 0;
    if (expired) {
        clear_lease(c);
    }
    resolve_outputs(c);
    return expired;
}

static int apply_manual(device_ctrl_t *c, int is_led, int on, int timeout_ms, uint32_t now_ms)
{
    if (c == NULL || (on != 0 && on != 1) || !cmd_meta_valid_manual_timeout(timeout_ms)) {
        return CMD_ERR_ARG;
    }
    if (c->alarm_active) {
        return DEVICE_CTRL_PREEMPTED;
    }
    /* 即使调用方未先消费到期事件，也不能把另一维过期的人工值续回。 */
    (void)device_ctrl_tick(c, now_ms);
    if (is_led) {
        c->manual_led = on;
    } else {
        c->manual_fan = on;
    }
    c->manual_active = 1;
    c->lease_deadline_ms = now_ms + (uint32_t)(timeout_ms ? timeout_ms : c->manual_timeout_ms);
    resolve_outputs(c);
    return CMD_OK;
}

int device_ctrl_apply_led(device_ctrl_t *c, int on, int timeout_ms, uint32_t now_ms)
{
    return apply_manual(c, 1, on, timeout_ms, now_ms);
}

int device_ctrl_apply_fan(device_ctrl_t *c, int on, int timeout_ms, uint32_t now_ms)
{
    return apply_manual(c, 0, on, timeout_ms, now_ms);
}

int device_ctrl_apply_lock(device_ctrl_t *c, int lock_value, uint32_t now_ms)
{
    (void)now_ms;
    if (c == NULL || (lock_value != 0 && lock_value != 2)) {
        return CMD_ERR_ARG;
    }
    /* 与监测任务一致：重新布防/解锁均清报警，暖白灯默认灭/亮。 */
    device_ctrl_sync_defaults(c, lock_value, 0, lock_value == 2, c->default_fan);
    return CMD_OK;
}

void device_ctrl_note_alarm(device_ctrl_t *c, int alarm_active, uint32_t now_ms)
{
    (void)now_ms;
    if (c != NULL) {
        device_ctrl_sync_defaults(c, c->lock_state, alarm_active, c->default_led, c->default_fan);
    }
}

void device_ctrl_set_music(device_ctrl_t *c, int music_state, const char *track_id, int volume)
{
    int has_track = track_id != NULL && track_id[0] != '\0';

    if (c == NULL || music_state < 0 || music_state > 3 || !cmd_meta_valid_volume(volume) ||
        (has_track && !cmd_meta_valid_track_id(track_id))) {
        return;
    }
    c->music_state = music_state;
    c->music_volume = volume;
    if (has_track) {
        memmove(c->music_track_id, track_id, strlen(track_id) + 1);
    } else {
        c->music_track_id[0] = '\0';
    }
}

uint32_t device_ctrl_bump_version(device_ctrl_t *c)
{
    if (c == NULL) {
        return 0;
    }
    c->state_version = c->state_version >= INT32_MAX ? 0 : c->state_version + 1;
    return c->state_version;
}

int device_ctrl_outputs_changed(const device_ctrl_t *c, int led, int fan)
{
    return c != NULL && (c->led_out != led || c->fan_out != fan);
}
