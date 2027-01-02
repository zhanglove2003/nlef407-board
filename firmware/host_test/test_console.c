/* 控制台纯 C 主机自检。在 firmware 目录中执行：
 * gcc -std=c99 -Wall -Wextra -Werror -O2 -I. -Iinclude host_test/test_console.c cmd_meta.c device_ctrl.c -lm -o test_console
 * ./test_console
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cmd_meta.h"
#include "device_ctrl.h"

static int g_pass = 0;
static int g_fail = 0;

static void check_int(const char *name, int got, int exp)
{
    if (got == exp) {
        g_pass++;
        printf("  [PASS] %-28s got=%d exp=%d\n", name, got, exp);
    } else {
        g_fail++;
        printf("  [FAIL] %-28s got=%d exp=%d\n", name, got, exp);
    }
}

static void test_meta(void)
{
    const char *id32 = "0123456789abcdef0123456789abcdef";
    const char *id33 = "0123456789abcdef0123456789abcdefg";
    cmd_meta_t m;
    cmd_ack_t a;
    int *flags[] = {&m.has_lock, &m.has_buzzer, &m.has_temp_max, &m.has_temp_min, &m.has_tilt_max,
                    &m.has_led, &m.has_fan, &m.has_music, &m.has_volume};
    size_t i;

    printf("\n== 1. Command fields ==\n");
    check_int("id one byte", cmd_meta_valid_id("a"), 1);
    check_int("id alphabet", cmd_meta_valid_id("Az0_9-"), 1);
    check_int("id null", cmd_meta_valid_id(NULL), 0);
    check_int("id empty", cmd_meta_valid_id(""), 0);
    check_int("id 32", cmd_meta_valid_id(id32), 1);
    check_int("id 33", cmd_meta_valid_id(id33), 0);
    check_int("id space", cmd_meta_valid_id("a b"), 0);
    check_int("id non-ASCII", cmd_meta_valid_id("指令"), 0);
    check_int("id dot", cmd_meta_valid_id("a.b"), 0);
    check_int("track dot", cmd_meta_valid_track_id("A-b_1.ima"), 1);
    check_int("track empty", cmd_meta_valid_track_id(""), 0);
    check_int("track path", cmd_meta_valid_track_id("a/b"), 0);
    check_int("track 32", cmd_meta_valid_track_id(id32), 1);
    check_int("track 33", cmd_meta_valid_track_id(id33), 0);
    check_int("ttl 999", cmd_meta_valid_ttl(999), 0);
    check_int("ttl 1000", cmd_meta_valid_ttl(1000), 1);
    check_int("ttl 60000", cmd_meta_valid_ttl(60000), 1);
    check_int("ttl 60001", cmd_meta_valid_ttl(60001), 0);
    check_int("timeout -1", cmd_meta_valid_manual_timeout(-1), 0);
    check_int("timeout 0", cmd_meta_valid_manual_timeout(0), 1);
    check_int("timeout 600000", cmd_meta_valid_manual_timeout(600000), 1);
    check_int("timeout 600001", cmd_meta_valid_manual_timeout(600001), 0);
    check_int("volume -1", cmd_meta_valid_volume(-1), 0);
    check_int("volume 0", cmd_meta_valid_volume(0), 1);
    check_int("volume 100", cmd_meta_valid_volume(100), 1);
    check_int("volume 101", cmd_meta_valid_volume(101), 0);
    check_int("music -1", cmd_meta_valid_music(-1), 0);
    check_int("music stop", cmd_meta_valid_music(0), 1);
    check_int("music play", cmd_meta_valid_music(1), 1);
    check_int("music pause", cmd_meta_valid_music(2), 1);
    check_int("music next", cmd_meta_valid_music(3), 1);
    check_int("music 4", cmd_meta_valid_music(4), 0);

    cmd_meta_reset(&m);
    check_int("default TTL", m.ttl_ms, 10000);
    check_int("default version", m.state_version, 0);
    m.has_manual_timeout = m.has_track_id = 1;
    check_int("metadata only", cmd_meta_has_action(&m), 0);
    for (i = 0; i < sizeof(flags) / sizeof(flags[0]); i++) {
        cmd_meta_reset(&m);
        *flags[i] = 1;
        check_int("single action, zero value", cmd_meta_has_action(&m), 1);
        check_int("cloud action without cmd_id", cmd_meta_valid_cloud_action(&m), 0);
        memcpy(m.cmd_id, "a", 2);
        check_int("cloud action with cmd_id", cmd_meta_valid_cloud_action(&m), 1);
    }
    cmd_meta_reset(&m);
    check_int("reset clears actions", cmd_meta_has_action(&m), 0);
    check_int("cloud null", cmd_meta_valid_cloud_action(NULL), 0);
    memcpy(m.cmd_id, id32, sizeof(m.cmd_id));
    check_int("cloud id without action", cmd_meta_valid_cloud_action(&m), 0);
    m.has_lock = 1;
    check_int("cloud 32-byte id", cmd_meta_valid_cloud_action(&m), 1);
    m.lock_value = 1;
    check_int("bad value needs terminal", cmd_meta_valid_cloud_action(&m), 1);
    memset(m.cmd_id, 'x', sizeof(m.cmd_id));
    check_int("cloud unterminated id", cmd_meta_valid_cloud_action(&m), 0);
    memcpy(m.cmd_id, "bad.id", sizeof("bad.id"));
    check_int("cloud invalid id", cmd_meta_valid_cloud_action(&m), 0);
    m.cmd_id[0] = 0;
    check_int("cloud missing id", cmd_meta_valid_cloud_action(&m), 0);
    check_int("local action without id", cmd_meta_has_action(&m), 1);
    cmd_ack_set(&a, id32, CMD_RESULT_REJECTED, CMD_REASON_STALE_VERSION);
    check_int("ack id", strcmp(a.cmd_id, id32), 0);
    check_int("ack result", a.result, 2);
    check_int("ack reason", a.reason, 3);
    cmd_ack_set(&a, id33, CMD_RESULT_REJECTED, CMD_REASON_INVALID_VALUE);
    check_int("ack no truncated id", a.cmd_id[0], 0);
}

static void test_thresholds(void)
{
    cmd_meta_t m;
    double min, max, tilt;

    printf("\n== 2. Thresholds ==\n");
    check_int("threshold field sizes", sizeof(m.temp_min) == sizeof(double) &&
              sizeof(m.temp_max) == sizeof(double) && sizeof(m.tilt_max) == sizeof(double), 1);
    check_int("temp min", cmd_meta_valid_temp(-40), 1);
    check_int("temp max", cmd_meta_valid_temp(125), 1);
    check_int("temp -40.1", cmd_meta_valid_temp(-40.1), 0);
    check_int("temp 125.1", cmd_meta_valid_temp(125.1), 0);
    check_int("temp low", cmd_meta_valid_temp(-40.01), 0);
    check_int("temp high", cmd_meta_valid_temp(125.01), 0);
    check_int("temp NaN", cmd_meta_valid_temp(NAN), 0);
    check_int("temp Inf", cmd_meta_valid_temp(INFINITY), 0);
    check_int("temp -Inf", cmd_meta_valid_temp(-INFINITY), 0);
    check_int("tilt min", cmd_meta_valid_tilt(5), 1);
    check_int("tilt max", cmd_meta_valid_tilt(90), 1);
    check_int("tilt 4.9", cmd_meta_valid_tilt(4.9), 0);
    check_int("tilt 90.1", cmd_meta_valid_tilt(90.1), 0);
    check_int("tilt low", cmd_meta_valid_tilt(4.99), 0);
    check_int("tilt high", cmd_meta_valid_tilt(90.01), 0);
    check_int("tilt NaN", cmd_meta_valid_tilt(NAN), 0);
    check_int("tilt Inf", cmd_meta_valid_tilt(INFINITY), 0);
    check_int("tilt -Inf", cmd_meta_valid_tilt(-INFINITY), 0);
    cmd_meta_reset(&m);
    m.has_temp_min = 1;
    m.temp_min = -4.25;
    check_int("partial", cmd_meta_validate_thresholds(&m, 2, 30, 35, &min, &max, &tilt), CMD_OK);
    check_int("preserve unset", min == -4.25 && max == 30 && tilt == 35, 1);
    m.temp_min = 30;
    check_int("min equals max", cmd_meta_validate_thresholds(&m, 2, 30, 35, &min, &max, &tilt), CMD_ERR_ARG);
    m.temp_min = 31.25;
    check_int("min above max", cmd_meta_validate_thresholds(&m, 2, 30, 35, &min, &max, &tilt), CMD_ERR_ARG);
    m.has_temp_max = m.has_tilt_max = 1;
    m.temp_max = 42.5;
    m.tilt_max = 38.75;
    check_int("atomic pair", cmd_meta_validate_thresholds(&m, 2, 30, 35, &min, &max, &tilt), CMD_OK);
    check_int("double precision", min == 31.25 && max == 42.5 && tilt == 38.75, 1);
    m.tilt_max = NAN;
    check_int("reject bad tilt", cmd_meta_validate_thresholds(&m, 2, 30, 35, &min, &max, &tilt), CMD_ERR_ARG);
    check_int("restore entire set", min == 2 && max == 30 && tilt == 35, 1);
    m.has_temp_min = 0;
    m.temp_max = 1.75;
    m.tilt_max = 50.5;
    check_int("max below current min",
              cmd_meta_validate_thresholds(&m, min, max, tilt, &min, &max, &tilt), CMD_ERR_ARG);
    check_int("no partial tilt write", min == 2 && max == 30 && tilt == 35, 1);
    m.temp_max = INFINITY;
    check_int("nonfinite update",
              cmd_meta_validate_thresholds(&m, min, max, tilt, &min, &max, &tilt), CMD_ERR_ARG);
    check_int("unchanged after Inf", min == 2 && max == 30 && tilt == 35, 1);
}

static void test_time_dedup(void)
{
    const uint32_t start = 0xFFFFFF00u;
    const char *ids[] = {"a", "b", "c", "d", "e", "f", "g", "h"};
    cmd_dedup_t d;
    int i;

    printf("\n== 3. Tick wrap and deduplication ==\n");
    check_int("before wrap deadline", cmd_meta_deadline_passed(0xF0, start, 1000), 0);
    check_int("elapsed 512", cmd_meta_deadline_passed(0x100, start, 1000), 0);
    check_int("exactly 512", cmd_meta_deadline_passed(0x100, start, 512), 1);
    check_int("exactly 1000", cmd_meta_deadline_passed(0x2E8, start, 1000), 1);
    check_int("remaining", cmd_meta_remaining(0x100, start, 1000), 488);
    check_int("last millisecond", cmd_meta_remaining(0x2E7, start, 1000), 1);
    check_int("remaining at deadline", cmd_meta_remaining(0x2E8, start, 1000), 0);
    check_int("remaining saturated", cmd_meta_remaining(0x2E9, start, 1000), 0);
    cmd_dedup_init(&d);
    check_int("empty", cmd_dedup_check(&d, "", 0), 0);
    check_int("missing", cmd_dedup_check(&d, NULL, 1), 0);
    check_int("invalid", cmd_dedup_check(&d, "bad id", 2), CMD_ERR_ARG);
    check_int("not recorded", d.count, 0);
    check_int("new", cmd_dedup_check(&d, "a", start), 0);
    check_int("dup across wrap", cmd_dedup_check(&d, "a", start + 29999), 1);
    check_int("window boundary", cmd_dedup_check(&d, "a", start + 30000), 0);
    check_int("no stale entry", d.count, 1);
    check_int("registered again", cmd_dedup_check(&d, "a", start + 30001), 1);
    check_int("window passed", cmd_dedup_check(&d, "a", start + 60001), 0);
    cmd_dedup_init(&d);
    for (i = 0; i < 8; i++) {
        check_int("fill slot", cmd_dedup_check(&d, ids[i], i), 0);
    }
    check_int("ring full", d.count, 8);
    check_int("ninth", cmd_dedup_check(&d, "i", 8), 0);
    check_int("second retained", cmd_dedup_check(&d, "b", 9), 1);
    check_int("oldest evicted", cmd_dedup_check(&d, "a", 10), 0);
    check_int("force add", cmd_dedup_force_add(&d, "z", 11), CMD_OK);
    check_int("forced duplicate", cmd_dedup_check(&d, "z", 12), 1);
    check_int("force invalid", cmd_dedup_force_add(&d, "a/b", 13), CMD_ERR_ARG);
    check_int("slots", CMD_DEDUP_SLOTS, 8);
    check_int("window ms", CMD_DEDUP_WINDOW_MS, 30000);
    cmd_dedup_init(&d);
    check_int("first id", cmd_dedup_check(&d, "fan_7", 0), 0);
    check_int("case distinct", cmd_dedup_check(&d, "Fan_7", 100), 0);
    check_int("repeat no renewal", cmd_dedup_check(&d, "fan_7", 29999), 1);
    check_int("two slots occupied", d.count, 2);
    check_int("only first expired", cmd_dedup_check(&d, "fan_7", 30000), 0);
    check_int("second independent", cmd_dedup_check(&d, "Fan_7", 30099), 1);
    check_int("second expires", cmd_dedup_check(&d, "Fan_7", 30100), 0);
    check_int("first still active", cmd_dedup_check(&d, "fan_7", 30101), 1);
}

static void test_lease(void)
{
    device_ctrl_t c;

    printf("\n== 4. Manual outputs and lease ==\n");
    device_ctrl_init(&c, 42, 100);
    check_int("boot id", c.boot_id, 42);
    check_int("version initial", c.state_version, 0);
    check_int("lease initial", c.manual_active, 0);
    check_int("outputs off", c.led_out == 0 && c.fan_out == 0 && c.buzzer_on == 0, 1);
    check_int("no change", device_ctrl_outputs_changed(&c, 0, 0), 0);
    check_int("bad led", device_ctrl_apply_led(&c, 2, 100, 100), CMD_ERR_ARG);
    check_int("bad timeout", device_ctrl_apply_fan(&c, 1, 600001, 100), CMD_ERR_ARG);
    check_int("no effect on failure", c.manual_active, 0);
    check_int("led on", device_ctrl_apply_led(&c, 1, 0, 100), CMD_OK);
    check_int("lease active", c.manual_active, 1);
    check_int("led only", c.led_out == 1 && c.fan_out == 0, 1);
    check_int("led change", device_ctrl_outputs_changed(&c, 0, 0), 1);
    check_int("default lease", c.lease_deadline_ms, 60100);
    check_int("fan on", device_ctrl_apply_fan(&c, 1, 500, 60000), CMD_OK);
    check_int("refreshed deadline", c.lease_deadline_ms, 60500);
    check_int("fan change", device_ctrl_outputs_changed(&c, 1, 0), 1);
    check_int("previous deadline", device_ctrl_tick(&c, 60100), 0);
    check_int("both on", c.led_out == 1 && c.fan_out == 1, 1);
    check_int("timeout", device_ctrl_tick(&c, 60500), 1);
    check_int("lease ended", c.manual_active, 0);
    check_int("default restored", c.led_out == 0 && c.fan_out == 0, 1);
    check_int("one-shot timeout", device_ctrl_tick(&c, 60501), 0);
    device_ctrl_sync_defaults(&c, 2, 0, 1, 0);
    check_int("manual off", device_ctrl_apply_led(&c, 0, 1000, 0xFFFFFF00u), CMD_OK);
    device_ctrl_sync_defaults(&c, 2, 0, 1, 1);
    check_int("override off, follow fan", c.manual_active && !c.led_out && c.fan_out, 1);
    check_int("wrapped lease live", device_ctrl_tick(&c, 0x2E7), 0);
    check_int("wrapped lease ends", device_ctrl_tick(&c, 0x2E8), 1);
    check_int("latest defaults", c.led_out && c.fan_out, 1);
    check_int("fan off", device_ctrl_apply_fan(&c, 0, 40, 800), CMD_OK);
    check_int("follow led", c.led_out && !c.fan_out, 1);
    check_int("new lease after idle", device_ctrl_apply_led(&c, 0, 50, 900), CMD_OK);
    check_int("no stale fan override", !c.led_out && c.fan_out, 1);
}

static void test_alarm_lock(void)
{
    device_ctrl_t c;

    printf("\n== 5. Alarm and lock ==\n");
    device_ctrl_init(&c, 44, 0);
    device_ctrl_apply_fan(&c, 1, 100, 0);
    device_ctrl_sync_defaults(&c, 1, 1, 1, 0);
    check_int("alarm clears lease", c.manual_active, 0);
    check_int("alarm defaults", c.led_out && !c.fan_out, 1);
    check_int("alarm rejects led", device_ctrl_apply_led(&c, 0, 100, 1), -2);
    check_int("alarm rejects fan", device_ctrl_apply_fan(&c, 1, 100, 2), -2);
    check_int("unchanged on reject", c.led_out && !c.fan_out && !c.manual_active, 1);
    device_ctrl_sync_defaults(&c, 1, 1, 0, 0);
    check_int("blink off phase", c.led_out, 0);
    check_int("no second event", device_ctrl_tick(&c, 100), 0);
    check_int("lock 1 invalid", device_ctrl_apply_lock(&c, 1, 101), -1);
    check_int("still alarm", c.alarm_active, 1);
    check_int("unlock", device_ctrl_apply_lock(&c, 2, 102), 0);
    check_int("unlocked defaults", c.lock_state == 2 && c.led_out && !c.alarm_active && !c.fan_out, 1);
    check_int("rearm", device_ctrl_apply_lock(&c, 0, 103), 0);
    check_int("armed defaults", c.lock_state == 0 && !c.led_out, 1);
    device_ctrl_apply_led(&c, 1, 100, 104);
    device_ctrl_note_alarm(&c, 1, 105);
    check_int("note alarm clears", !c.manual_active && !c.led_out, 1);
    device_ctrl_note_alarm(&c, 0, 106);
    check_int("no auto-resume", !c.manual_active && !c.led_out && !c.alarm_active, 1);
}

static void test_version_music(void)
{
    device_ctrl_t c;

    printf("\n== 6. Version and music summary ==\n");
    device_ctrl_init(&c, 45, 0);
    check_int("music defaults", c.music_state == 0 && c.music_volume == 80 && !c.music_track_id[0], 1);
    device_ctrl_set_music(&c, 3, "track_1.ima", 40);
    check_int("prefetch", c.music_state == 3 && c.music_volume == 40, 1);
    check_int("track id", strcmp(c.music_track_id, "track_1.ima"), 0);
    device_ctrl_set_music(&c, 1, c.music_track_id, 50);
    check_int("play", c.music_state == 1 && c.music_volume == 50, 1);
    device_ctrl_set_music(&c, 2, "bad id", 90);
    check_int("invalid summary ignored", c.music_state == 1 && c.music_volume == 50, 1);
    device_ctrl_set_music(&c, 0, NULL, 0);
    check_int("clear track", c.music_state == 0 && !c.music_track_id[0], 1);
    device_ctrl_apply_led(&c, 1, 0, 10);
    device_ctrl_apply_fan(&c, 1, 0, 10);
    check_int("no implicit bump", c.state_version, 0);
    check_int("one bump per command", device_ctrl_bump_version(&c), 1);
    check_int("next version", device_ctrl_bump_version(&c), 2);
    c.state_version = INT32_MAX - 1;
    check_int("max version", device_ctrl_bump_version(&c), INT32_MAX);
    check_int("version wraps", device_ctrl_bump_version(&c), 0);
    device_ctrl_bump_version(&c);
    device_ctrl_init(&c, 46, 0);
    check_int("reboot", c.boot_id == 46 && c.state_version == 0 && !c.manual_active, 1);
}

static void test_ack_codes(void)
{
    printf("\n== 7. Wire codes ==\n");
    check_int("accepted", CMD_RESULT_ACCEPTED, 0);
    check_int("applied", CMD_RESULT_APPLIED, 1);
    check_int("rejected", CMD_RESULT_REJECTED, 2);
    check_int("expired result", CMD_RESULT_EXPIRED, 3);
    check_int("timeout", CMD_RESULT_TIMEOUT, 4);
    check_int("duplicate", CMD_RESULT_DUPLICATE, 5);
    check_int("none", CMD_REASON_NONE, 0);
    check_int("unsupported", CMD_REASON_UNSUPPORTED, 1);
    check_int("invalid value", CMD_REASON_INVALID_VALUE, 2);
    check_int("stale version", CMD_REASON_STALE_VERSION, 3);
    check_int("expired reason", CMD_REASON_EXPIRED, 4);
    check_int("preempted by alarm", CMD_REASON_PREEMPTED_BY_ALARM, 5);
    check_int("busy", CMD_REASON_BUSY, 6);
    check_int("no track", CMD_REASON_NO_TRACK, 7);
    check_int("stream unavailable", CMD_REASON_STREAM_UNAVAILABLE, 8);
}

/* 契约示例 8/9：模拟上层保存原回执、按命令或租约事件显式更新版本。 */
static void test_lease_events(void)
{
    device_ctrl_t c;
    cmd_dedup_t d;
    cmd_ack_t applied, event;
    const uint32_t start = 0u - 5000u; /* 截止恰好回绕到 0，不能当作无租约。 */

    printf("\n== 8. Duplicate and lease events ==\n");
    device_ctrl_init(&c, 43, start);
    c.state_version = 4;
    cmd_dedup_init(&d);
    check_int("fan_7 new", cmd_dedup_check(&d, "fan_7", start), 0);
    check_int("fan_7 apply", device_ctrl_apply_fan(&c, 1, 5000, start), CMD_OK);
    check_int("fan_7 version", device_ctrl_bump_version(&c), 5);
    cmd_ack_set(&applied, "fan_7", CMD_RESULT_APPLIED, CMD_REASON_NONE);
    check_int("fan_7 duplicate", cmd_dedup_check(&d, "fan_7", start + 2000), 1);
    cmd_ack_set(&event, applied.cmd_id, CMD_RESULT_DUPLICATE, CMD_REASON_NONE);
    check_int("duplicate (5,0)", event.result == 5 && event.reason == 0, 1);
    check_int("original kept", applied.result == 1 && c.state_version == 5 && c.lease_deadline_ms == 0, 1);
    check_int("last tick before zero", device_ctrl_tick(&c, UINT32_MAX), 0);
    check_int("fan on until deadline", c.manual_active && !device_ctrl_outputs_changed(&c, 0, 1), 1);
    check_int("consume before new lease", device_ctrl_tick(&c, 0), 1);
    check_int("expiry version", device_ctrl_bump_version(&c), 6);
    cmd_ack_set(&event, applied.cmd_id, CMD_RESULT_TIMEOUT, CMD_REASON_NONE);
    check_int("fan_7 (4,0)", strcmp(event.cmd_id, "fan_7") == 0 && event.result == 4 && event.reason == 0, 1);
    check_int("both back to default", !c.manual_active && !device_ctrl_outputs_changed(&c, 0, 0), 1);

    check_int("fan_8 same tick", cmd_dedup_check(&d, "fan_8", 0), 0);
    check_int("fan_8 apply", device_ctrl_apply_fan(&c, 1, 0, 0), CMD_OK);
    check_int("fan_8 version", device_ctrl_bump_version(&c), 7);
    cmd_ack_set(&applied, "fan_8", CMD_RESULT_APPLIED, CMD_REASON_NONE);
    check_int("new lease active", c.manual_active && c.fan_out, 1);
    device_ctrl_sync_defaults(&c, 1, 1, 1, 0);
    check_int("preempted", !c.manual_active && c.alarm_active && c.led_out && !c.fan_out, 1);
    check_int("both outputs changed", device_ctrl_outputs_changed(&c, 0, 1), 1);
    check_int("preemption version", device_ctrl_bump_version(&c), 8);
    cmd_ack_set(&event, applied.cmd_id, CMD_RESULT_TIMEOUT, CMD_REASON_PREEMPTED_BY_ALARM);
    check_int("fan_8 (4,5)", strcmp(event.cmd_id, "fan_8") == 0 && event.result == 4 && event.reason == 5, 1);
    check_int("fan_9 refused", device_ctrl_apply_fan(&c, 1, 0, 1), DEVICE_CTRL_PREEMPTED);
    cmd_ack_set(&event, "fan_9", CMD_RESULT_REJECTED, CMD_REASON_PREEMPTED_BY_ALARM);
    check_int("fan_9 (2,5)", strcmp(event.cmd_id, "fan_9") == 0 && event.result == 2 && event.reason == 5, 1);
    check_int("no late timeout", device_ctrl_tick(&c, 60000), 0);
    check_int("stable boot and version", c.boot_id == 43 && c.state_version == 8, 1);
}

int main(void)
{
    printf("==== coldchain console host_test ====\n");
    test_meta();
    test_thresholds();
    test_time_dedup();
    test_lease();
    test_alarm_lock();
    test_version_music();
    test_ack_codes();
    test_lease_events();
    printf("\n==== SUMMARY: PASS=%d FAIL=%d ====\n", g_pass, g_fail);
    return (g_fail == 0) ? 0 : 1;
}
