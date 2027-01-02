/* ColdChain: one owner for sampling, command execution, outputs and rendering. */
#include "app_monitor.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "app_config.h"
#include "cmsis_os2.h"
#include "iot_mqtt.h"
#include "sensor_drv.h"
#include "voice_drv.h"
#include "audio_service.h"
#include "device_ctrl.h"
#include "display.h"
#include "provision_service.h"

/* 让算法模块使用 app_config.h 中的集中配置 */
#define ALGO_FILTER_N            APP_FILTER_N
#define ALGO_IMPACT_HIGH_G       APP_IMPACT_HIGH_G
#define ALGO_IMPACT_LOW_G        APP_IMPACT_LOW_G
#define ALGO_TILT_CONFIRM_COUNT  APP_TILT_CONFIRM_COUNT
#include "algo_core.h"

#if APP_ACK_QUEUE_DEPTH < 4 || APP_CMD_QUEUE_DEPTH < 1
#error "Need space for a command, superseded play, play completion and lease event"
#endif

typedef struct {
    cmd_meta_t cmd;
    uint32_t session; /* 0: local compatibility API */
} request_t;

/* Only copies, indices and flags cross the task boundary. */
static struct {
    app_telemetry_t tel;
    app_thresholds_t th;
    request_t requests[APP_CMD_QUEUE_DEPTH];
    app_post_t posts[APP_ACK_QUEUE_DEPTH];
    unsigned first, count, head, used;
    uint32_t ticket, session, generation, sample_id;
    int ready, report_flag, sample_pending, net_event, pause, mqtt_busy, debug;
} g_sh;
static osMutexId_t g_mutex;

typedef struct {
    int pressed, fired, released;
    uint32_t since;
} key_t;

/* Monitor-private desired state vs. last successful driver outputs in tel. */
static struct {
    device_ctrl_t ctrl;
    cmd_dedup_t dedup;
    app_telemetry_t tel;
    app_thresholds_t th;
    algo_movavg_t temp, humi;
    algo_tilt_t tilt;
    char lease_id[CMD_ID_MAX_LEN + 1];
    request_t play;
    int pending, signoff_pending, sampled, real_sample;
    int state, alarm, muted, beep, prompt_posted;
    uint32_t beep_start, alarm_start, event_start, ip_start, pause_start;
    int showing_event, was_provisioning, show_ip, pause_warned;
    avatar_event_t event;
    key_t key0, key1;
} g;
static uint32_t g_sample_count;

static void sh_lock(void)
{
    if (g_mutex != NULL) {
        osMutexAcquire(g_mutex, osWaitForever);
    }
}

static void sh_unlock(void)
{
    if (g_mutex != NULL) {
        osMutexRelease(g_mutex);
    }
}

/* Tick wrap is measured before scaling. Keep the fractional part even when
 * called by the Paho thread between monitor ticks. No mutex in that callback. */
uint32_t app_monitor_now_ms(void)
{
    static uint32_t last, ms, fraction;
    uint32_t hz = osKernelGetTickFreq();
    int32_t locked = osKernelLock();
    uint32_t tick = osKernelGetTickCount();
    uint64_t elapsed = (uint64_t)(tick - last) * 1000u + fraction;
    last = tick;
    if (hz) {
        ms += (uint32_t)(elapsed / hz);
        fraction = (uint32_t)(elapsed % hz);
    }
    uint32_t result = ms;
    if (locked == 0) (void)osKernelUnlock();
    return result;
}

int app_monitor_mqtt_begin(void)
{
    sh_lock();
    int ok = g_sh.ready && !g_sh.pause;
    if (ok && !g_sh.mqtt_busy) {
        g_sh.mqtt_busy = 1;
        if (!++g_sh.session) ++g_sh.session;
    }
    sh_unlock();
    return ok;
}

int app_monitor_mqtt_pause_requested(void)
{
    sh_lock();
    int pause = !g_sh.ready || g_sh.pause;
    sh_unlock();
    return pause;
}

void app_monitor_mqtt_end(void)
{
    sh_lock();
    g_sh.mqtt_busy = 0;
    sh_unlock();
}

int app_monitor_mqtt_idle(void)
{
    /* Also fence startup, gaps between sessions and deferred SDK teardown. */
    if (iot_mqtt_worker_alive()) return 0;
    sh_lock();
    int busy = g_sh.mqtt_busy;
    sh_unlock();
    return !busy && !iot_mqtt_is_connected();
}

static int session_live(uint32_t session)
{
    if (!session) return 1;
    sh_lock();
    int same = g_sh.mqtt_busy && !g_sh.pause && g_sh.session == session;
    sh_unlock();
    return same && iot_mqtt_is_connected() && provision_service_connected();
}

static int enqueue(const cmd_meta_t *cmd, int cloud)
{
    /* Local shell commands have no cloud receipt. Never give the network
     * path that exemption, even when a caller bypasses the MQTT decoder. */
    if (cloud ? !cmd_meta_valid_cloud_action(cmd) : !cmd_meta_has_action(cmd)) return -1;
    sh_lock();
    if (!g_sh.ready || (cloud && (g_sh.pause || !g_sh.mqtt_busy)) ||
        g_sh.count == APP_CMD_QUEUE_DEPTH || g_sh.used + g_sh.count > APP_ACK_QUEUE_DEPTH - 4) {
        sh_unlock();
        return -2;
    }
    request_t *r = &g_sh.requests[(g_sh.first + g_sh.count++) % APP_CMD_QUEUE_DEPTH];
    r->cmd = *cmd;
    r->session = cloud ? g_sh.session : 0;
    sh_unlock();
    return 0;
}

int app_monitor_submit_cmd(const cmd_meta_t *cmd)
{
    return enqueue(cmd, 1);
}

/* Single producer. A request can emit two records (supersession + accepted),
 * and at most one live lease and one pending play can finish autonomously. */
static int take_request(request_t *out)
{
    sh_lock();
    int available = g_sh.count && g_sh.used <= APP_ACK_QUEUE_DEPTH - 4;
    if (available) {
        *out = g_sh.requests[g_sh.first];
        g_sh.first = (g_sh.first + 1) % APP_CMD_QUEUE_DEPTH;
        --g_sh.count;
    }
    sh_unlock();
    return available;
}

/* Snapshot and change token must be read in one critical section. Never
 * attach measurements to an acknowledgement, even when it shares a tick. */
static void state_locked(app_post_t *out)
{
    memset(out, 0, sizeof(*out));
    out->tel = g_sh.tel;
    out->changed = g_sh.report_flag;
    out->generation = g_sh.generation;
    out->has_sample = g_sh.sample_pending;
    out->sample_id = g_sh.sample_id;
}

void app_monitor_peek_state(app_post_t *out, int resync)
{
    if (!out) return;
    sh_lock();
    if (resync) g_sh.sample_pending = 0;
    state_locked(out);
    sh_unlock();
}

int app_monitor_peek_post(app_post_t *out)
{
    if (!out) return 0;
    sh_lock();
    int event = g_sh.used != 0;
    if (event) *out = g_sh.posts[g_sh.head];
    else state_locked(out);
    sh_unlock();
    return event;
}

void app_monitor_post_sent(const app_post_t *post)
{
    if (!post) return;
    sh_lock();
    if (post->ticket) {
        if (g_sh.used && g_sh.posts[g_sh.head].ticket == post->ticket) {
            g_sh.head = (g_sh.head + 1) % APP_ACK_QUEUE_DEPTH;
            --g_sh.used;
        }
    } else {
        if (post->generation == g_sh.generation) g_sh.report_flag = 0;
        if (post->has_sample && post->sample_id == g_sh.sample_id) g_sh.sample_pending = 0;
    }
    g_sh.net_event = 1;
    sh_unlock();
}

static void play_prompt(int id)
{
    if (!audio_service_play_prompt(id)) g.prompt_posted = 1;
}

static void sync_music(void)
{
    int state = audio_service_music_state();
    int volume = audio_service_volume();
    device_ctrl_set_music(&g.ctrl, state, audio_service_track_id(), volume);
    /* The DMA owner drains clips and handles prompt(0) itself. Only resumed
     * playback proves completion here; never infer it from a timer. */
    if (g.prompt_posted && state == AUDIO_MUSIC_PLAYING) {
        g.prompt_posted = 0;
        audio_service_on_prompt_done();
    }
}

static void mirror(const char *id, int result, int reason)
{
    app_telemetry_t *t = &g.tel;
    t->lock_state = g.state;
    t->alarm_type = g.alarm;
    t->buzzer_on = (g.state == APP_LOCK_ALARM && !g.muted) || buzzer_get();
    t->boot_id = g.ctrl.boot_id;
    t->state_version = g.ctrl.state_version;
    t->manual_active = g.ctrl.manual_active;
    t->music_state = g.ctrl.music_state;
    memcpy(t->music_track_id, g.ctrl.music_track_id, sizeof(t->music_track_id));
    t->music_volume = g.ctrl.music_volume;
    cmd_ack_t ack = {0};
    if (id) cmd_ack_set(&ack, id, result, reason);

    sh_lock();
    const app_telemetry_t *prev = &g_sh.tel;
    if (prev->lock_state != g.state || prev->alarm_type != g.alarm ||
        prev->buzzer_on != t->buzzer_on || prev->music_state != t->music_state ||
        prev->state_version != t->state_version || prev->temp_valid != t->temp_valid) {
        ++g_sh.generation;
        g_sh.report_flag = 1;
    }
    if (g.sampled) {
        ++g_sh.sample_id;
        g_sh.sample_pending = g.real_sample;
        g.sampled = 0;
    }
    g_sh.tel = *t;
    g_sh.th = g.th;
    if (ack.cmd_id[0]) {
        app_post_t *p = &g_sh.posts[(g_sh.head + g_sh.used++) % APP_ACK_QUEUE_DEPTH];
        if (!++g_sh.ticket) ++g_sh.ticket;
        memset(p, 0, sizeof(*p));
        p->ticket = g_sh.ticket;
        p->generation = g_sh.generation;
        p->tel = *t;
        p->ack = ack;
    }
    sh_unlock();
}

static void notify(avatar_event_t ev)
{
    if (g.event != AVATAR_EV_ERROR) g.event = ev;
}

static int drive(const device_ctrl_t *ctrl, int force_led, int force_fan)
{
    int rc = 0;
    if (force_led || ctrl->led_out != g.tel.led_state) {
        if (!led_warm_set(ctrl->led_out)) g.tel.led_state = ctrl->led_out;
        else rc = -1;
    }
    if (force_fan || ctrl->fan_out != g.tel.fan_state) {
        if (!fan_set(ctrl->fan_out)) g.tel.fan_state = ctrl->fan_out;
        else rc = -1;
    }
    if (rc) notify(AVATAR_EV_ERROR);
    return rc;
}

enum { BEEP_NONE, BEEP_UNLOCK, BEEP_TEST };

static void advance_outputs(uint32_t now)
{
    int alarm = g.state == APP_LOCK_ALARM;
    int phase = (now - g.alarm_start) % APP_ALARM_BLINK_MS < APP_ALARM_BLINK_MS / 2;
    int leased = g.ctrl.manual_active;
    char owner[sizeof(g.lease_id)];
    memcpy(owner, g.lease_id, sizeof(owner));
    /* An alarm edge wins even on the exact expiry tick. */
    int expired = !alarm && device_ctrl_tick(&g.ctrl, now);
    device_ctrl_sync_defaults(&g.ctrl, g.state, alarm,
                              alarm ? phase : g.state == APP_LOCK_UNLOCKED, 0);
    (void)drive(&g.ctrl, 0, 0);

    uint32_t age = now - g.beep_start;
    const unsigned period = APP_UNLOCK_BEEP_ON_MS + APP_UNLOCK_BEEP_OFF_MS;
    if ((g.beep == BEEP_TEST && age >= APP_TEST_BEEP_MS) ||
        (g.beep == BEEP_UNLOCK && age >= APP_UNLOCK_BEEP_COUNT * period)) g.beep = BEEP_NONE;
    int buzz = g.beep == BEEP_TEST || (g.beep == BEEP_UNLOCK ?
               age % period < APP_UNLOCK_BEEP_ON_MS : alarm && !g.muted && phase);
    if (buzzer_get() != buzz && buzzer_set(buzz)) notify(AVATAR_EV_ERROR);

    if (leased && (alarm || expired)) {
        g.lease_id[0] = 0;
        device_ctrl_bump_version(&g.ctrl);
        mirror(owner, CMD_RESULT_TIMEOUT, alarm ? CMD_REASON_PREEMPTED_BY_ALARM : CMD_REASON_NONE);
    }
}

static void commit_lock(int state, uint32_t now)
{
    if (state == APP_LOCK_UNLOCKED && g.state == state) return;
    g.state = state;
    g.alarm = ALGO_ALARM_NONE;
    g.muted = 0;
    algo_tilt_init(&g.tilt);
    if (state == APP_LOCK_ARMED) {
        algo_movavg_reset(&g.temp);
        algo_movavg_reset(&g.humi);
        g.beep = BEEP_NONE;
        play_prompt(VOICE_ID_REARMED);
    } else {
        g.beep = BEEP_UNLOCK;
        g.beep_start = now;
        play_prompt(VOICE_ID_UNLOCKED);
    }
}

static void local_lock(int state, uint32_t now)
{
    if (state == APP_LOCK_UNLOCKED && g.state == state) return;
    (void)device_ctrl_apply_lock(&g.ctrl, state, now);
    commit_lock(state, now);
    if (buzzer_set(state == APP_LOCK_UNLOCKED)) notify(AVATAR_EV_ERROR);
    else if (state == APP_LOCK_UNLOCKED) notify(AVATAR_EV_BUZZER);
}


static int alarm_priority(int alarm_type)
{
    switch (alarm_type) {
        case ALGO_ALARM_IMPACT: return 4;
        case ALGO_ALARM_TILT:   return 3;
        case ALGO_ALARM_TEMP:   return 2;
        case ALGO_ALARM_HUMI:   return 1;
        default:                return 0;
    }
}

/* 调试注入：无实物传感器时按 20 个采样点(10s)循环演示 正常→高温→正常→撞击→正常→倾倒 */
static void debug_inject_sample(double *t_raw, double *humi, double *ax, double *ay, double *az)
{
    uint32_t phase = (g_sample_count / 20u) % 6u;

    switch (phase) {
        case 1: /* 高温越限 */
            *t_raw = 33.5 + 0.2 * (double)(g_sample_count % 5u);
            *humi = 60.0;
            *ax = 0.0; *ay = 0.0; *az = 1.0;
            break;
        case 3: /* 剧烈撞击：合加速度 > 2.2g */
            *t_raw = 25.0;
            *humi = 55.0;
            *ax = 0.0; *ay = 0.0; *az = 2.6;
            break;
        case 5: /* 倾倒：tilt = 60°（连续保持） */
            *t_raw = 25.0;
            *humi = 55.0;
            *ax = 0.0; *ay = 0.8660254; *az = 0.5;
            break;
        default: /* 正常 */
            *t_raw = 25.0;
            *humi = 55.0;
            *ax = 0.0; *ay = 0.0; *az = 1.0;
            break;
    }
}

static void signoff_tick(uint32_t now)
{
    if (!g.signoff_pending) return;
    int result = provision_service_nfc_signoff_result();
    if (!result) return;
    g.signoff_pending = 0;
    if (result == 1) local_lock(APP_LOCK_UNLOCKED, now);
    else notify(AVATAR_EV_ERROR);
}

static void monitor_sample(uint32_t now)
{
    app_telemetry_t *t = &g.tel;
    app_thresholds_t *th = &g.th;
    double raw, humidity, ax, ay, az;
    sh_lock();
    int debug = g_sh.debug;
    sh_unlock();
    ++g_sample_count;
    int sht_rc = 0, accel_rc = 0;
    if (debug) {
        debug_inject_sample(&raw, &humidity, &ax, &ay, &az);
        t->temp_valid = t->accel_valid = 1;
    } else {
        sht_rc = sht3x_read(&raw, &humidity);
        accel_rc = lis2dh12_read_g(&ax, &ay, &az);
        t->temp_valid = !sht_rc && isfinite(raw) && isfinite(humidity);
        t->accel_valid = !accel_rc && isfinite(ax) && isfinite(ay) && isfinite(az);
        if (!g.signoff_pending && !provision_service_active()) {
            int rc = nfc_poll_unlock();
            if (rc == 1) {
                if (provision_service_nfc_request_signoff(now) == 0) g.signoff_pending = 1;
                else notify(AVATAR_EV_ERROR);
            } else if (rc < 0) notify(AVATAR_EV_ERROR);
        }
    }
    g.sampled = 1;
    g.real_sample = !debug && t->temp_valid;
    if (t->temp_valid) {
        t->temp_raw = raw;
        t->temp_filtered = algo_movavg_push(&g.temp, raw);
        t->humidity = algo_movavg_push(&g.humi, humidity);
    }
    if (t->accel_valid) {
        algo_accel_t a;
        algo_accel_metrics(ax, ay, az, &a);
        t->tilt_angle = a.tilt_angle;
        t->accel_g = a.accel_g;
        t->pitch = a.pitch;
        t->roll = a.roll;
        t->ax = ax;
        t->ay = ay;
        t->az = az;
    }
    /* -5: the NFC worker has the bus. No stale sample and no false alarm. */
    if ((!t->temp_valid && sht_rc != -5) || (!t->accel_valid && accel_rc != -5)) notify(AVATAR_EV_ERROR);
    if (g.state == APP_LOCK_UNLOCKED) return;
    int tilted = accel_rc == -5 ? 0 : algo_tilt_update(&g.tilt, t->accel_valid ? t->tilt_angle : 0.0,
                                                       th->tilt_max, APP_TILT_CONFIRM_COUNT);
    int alarm = algo_classify_alarm(t->temp_valid ? t->temp_filtered : (th->temp_min + th->temp_max) / 2,
                                    t->temp_valid ? t->humidity : 50, tilted, t->accel_valid ? t->accel_g : 1,
                                    th->temp_min, th->temp_max, th->humi_min, th->humi_max, th->tilt_max,
                                    APP_IMPACT_HIGH_G, APP_IMPACT_LOW_G);
    if (alarm_priority(alarm) <= alarm_priority(g.alarm)) return;
    if (g.state != APP_LOCK_ALARM) {
        g.muted = 0;
        g.alarm_start = app_monitor_now_ms();
    }
    g.state = APP_LOCK_ALARM;
    g.alarm = alarm;
    if (alarm == ALGO_ALARM_TEMP) play_prompt(VOICE_ID_TEMP_ALARM);
    if (alarm == ALGO_ALARM_TILT) play_prompt(VOICE_ID_TILT_ALARM);
    if (alarm == ALGO_ALARM_IMPACT) play_prompt(VOICE_ID_IMPACT_ALARM);
}

static int play_action(const cmd_meta_t *c)
{
    return c->has_music && (c->music == AUDIO_CMD_PLAY || c->music == AUDIO_CMD_NEXT);
}

/* The MQTT decoder checks envelope structure. Value errors are still
 * commands: record exactly one device terminal result under the original ID. */
static int validate_values(const cmd_meta_t *c, app_thresholds_t *th)
{
    if (!cmd_meta_has_action(c) || c->ttl_ms > INT32_MAX || !cmd_meta_valid_ttl((int)c->ttl_ms) ||
        c->state_version < 0 || (c->has_lock && c->lock_value != APP_CMD_LOCK_REARM &&
        c->lock_value != APP_CMD_LOCK_UNLOCK) ||
        (c->has_buzzer && (unsigned)c->buzzer > 1) || (c->has_led && (unsigned)c->led > 1) ||
        (c->has_fan && (unsigned)c->fan > 1) || (c->has_music && !cmd_meta_valid_music(c->music)) ||
        (c->has_volume && !cmd_meta_valid_volume(c->volume)) ||
        (c->has_manual_timeout && !cmd_meta_valid_manual_timeout(c->manual_timeout_ms)) ||
        cmd_meta_validate_thresholds(c, g.th.temp_min, g.th.temp_max, g.th.tilt_max,
                                     &th->temp_min, &th->temp_max, &th->tilt_max)) return CMD_REASON_INVALID_VALUE;
    if (c->has_music && (c->has_led || c->has_fan || c->has_lock || c->has_buzzer || c->has_temp_min ||
                         c->has_temp_max || c->has_tilt_max)) return CMD_REASON_INVALID_VALUE;
    if (c->has_track_id && (!cmd_meta_valid_track_id(c->track_id) ||
        !strcmp(c->track_id, ".") || !strcmp(c->track_id, "..")))
        return play_action(c) ? CMD_REASON_NO_TRACK : CMD_REASON_INVALID_VALUE;
    if (play_action(c) && !c->has_track_id && (c->music == AUDIO_CMD_PLAY || !g.ctrl.music_track_id[0]))
        return CMD_REASON_NO_TRACK;
    return CMD_REASON_NONE;
}

static int prepare(const cmd_meta_t *c, device_ctrl_t *next, uint32_t now)
{
    if ((c->has_led || c->has_fan) && g.state == APP_LOCK_ALARM) return CMD_REASON_PREEMPTED_BY_ALARM;
    if (c->has_fan && !APP_FAN_ENABLE) return CMD_REASON_UNSUPPORTED;
    if (c->has_lock && device_ctrl_apply_lock(next, c->lock_value, now)) return CMD_REASON_INVALID_VALUE;
    int timeout = c->has_manual_timeout ? c->manual_timeout_ms : 0;
    int rc = c->has_led ? device_ctrl_apply_led(next, c->led, timeout, now) : 0;
    if (!rc && c->has_fan) rc = device_ctrl_apply_fan(next, c->fan, timeout, now);
    if (rc == DEVICE_CTRL_PREEMPTED) return CMD_REASON_PREEMPTED_BY_ALARM;
    return rc ? CMD_REASON_INVALID_VALUE : CMD_REASON_NONE;
}

static void finish_play(int result, int reason)
{
    g.pending = 0;
    if (result == CMD_RESULT_APPLIED) {
        device_ctrl_bump_version(&g.ctrl);
        notify(AVATAR_EV_MUSIC);
    } else {
        notify(AVATAR_EV_ERROR);
    }
    mirror(g.play.cmd.cmd_id, result, reason);
}

static void check_play(uint32_t now)
{
    if (!g.pending) return;
    cmd_meta_t *c = &g.play.cmd;
    /* Re-read after the tick/command: PLAYING wins even at the TTL boundary.
     * Apply the requested volume only after this particular stream starts. */
    sync_music();
    if (g.ctrl.music_state == AUDIO_MUSIC_PLAYING && !strcmp(c->track_id, g.ctrl.music_track_id)) {
        if (c->has_volume && audio_service_set_volume(c->volume)) {
            (void)audio_service_music_cmd(AUDIO_CMD_STOP, NULL, -1, now);
            sync_music();
            finish_play(CMD_RESULT_REJECTED, CMD_REASON_STREAM_UNAVAILABLE);
            return;
        }
        if (c->has_volume) g.ctrl.music_volume = audio_service_volume();
        finish_play(CMD_RESULT_APPLIED, CMD_REASON_NONE);
        return;
    }
    int expired = cmd_meta_deadline_passed(now, c->recv_ms, c->ttl_ms);
    if (expired || !session_live(g.play.session)) {
        (void)audio_service_music_cmd(AUDIO_CMD_STOP, NULL, -1, now);
        sync_music();
        finish_play(expired ? CMD_RESULT_EXPIRED : CMD_RESULT_REJECTED,
                    expired ? CMD_REASON_EXPIRED : CMD_REASON_STREAM_UNAVAILABLE);
    } else if (g.ctrl.music_state != AUDIO_MUSIC_PREFETCH) {
        finish_play(CMD_RESULT_REJECTED, CMD_REASON_STREAM_UNAVAILABLE);
    }
}

static int apply_request(const request_t *r, app_thresholds_t th, uint32_t now)
{
    const cmd_meta_t *c = &r->cmd;
    device_ctrl_t next = g.ctrl;
    int rc = prepare(c, &next, now);
    if (rc) return rc;
    int unlock = c->has_lock && c->lock_value == APP_LOCK_UNLOCKED && g.state != APP_LOCK_UNLOCKED;
    int rearm = c->has_lock && c->lock_value == APP_LOCK_ARMED;
    int buzz = c->has_buzzer ? c->buzzer : unlock;
    int write_buzz = c->has_buzzer || unlock || rearm;
    int previous_buzz = buzzer_get(), previous_mute = g.muted, previous_beep = g.beep;
    int previous_led = g.tel.led_state, previous_fan = g.tel.fan_state;
    if (drive(&next, c->has_led, c->has_fan) || (write_buzz && buzzer_set(buzz))) {
        (void)drive(&g.ctrl, 0, 0);
        notify(AVATAR_EV_ERROR);
        return CMD_REASON_BUSY;
    }
    if (c->has_music) {
        rc = audio_service_music_cmd(c->music, c->has_track_id ? c->track_id : NULL,
                                     c->has_volume && !play_action(c) ? c->volume : -1, now);
    } else if (c->has_volume) {
        rc = audio_service_set_volume(c->volume);
    }
    if (rc) {
        (void)drive(&g.ctrl, 0, 0);
        if (write_buzz && buzzer_set(previous_buzz)) notify(AVATAR_EV_ERROR);
        return CMD_REASON_STREAM_UNAVAILABLE;
    }

    /* A renewal can move the deadline or owner without changing the state. */
    int changed = next.lock_state != g.state || next.manual_active != g.ctrl.manual_active ||
                  previous_led != g.tel.led_state || previous_fan != g.tel.fan_state ||
                  th.temp_min != g.th.temp_min || th.temp_max != g.th.temp_max || th.tilt_max != g.th.tilt_max;
    int old_music = g.ctrl.music_state, old_volume = g.ctrl.music_volume;
    g.th = th;
    g.ctrl = next;
    if (c->has_lock) commit_lock(c->lock_value, now);
    if (c->has_buzzer) {
        g.beep = buzz ? BEEP_TEST : BEEP_NONE;
        g.beep_start = now;
        if (!buzz) g.muted = 1;
    }
    changed |= g.muted != previous_mute || g.beep != previous_beep || buzzer_get() != previous_buzz;
    if (write_buzz && buzz) notify(AVATAR_EV_BUZZER);
    if (c->has_led || c->has_fan) {
        memcpy(g.lease_id, c->cmd_id, sizeof(g.lease_id));
        if (c->has_led) notify(AVATAR_EV_LED_TOGGLE);
        if (c->has_fan) notify(AVATAR_EV_FAN_TOGGLE);
    }
    sync_music();
    if (c->has_music && g.pending) {
        /* A successful replacement invalidates the prior intent, even for the same ID of track. */
        finish_play(CMD_RESULT_REJECTED, CMD_REASON_BUSY);
    }
    if (play_action(c)) {
        g.play = *r;
        if (!c->has_track_id) memcpy(g.play.cmd.track_id, g.ctrl.music_track_id, sizeof(g.play.cmd.track_id));
        g.pending = 1;
        if (g.ctrl.music_state == AUDIO_MUSIC_PREFETCH) {
            mirror(c->cmd_id, CMD_RESULT_ACCEPTED, CMD_REASON_NONE);
            notify(AVATAR_EV_LOADING);
        }
        check_play(now);
    } else {
        /* A newer standalone volume command supersedes the pending one. */
        if (c->has_volume && g.pending) g.play.cmd.has_volume = 0;
        if (changed || (c->has_music && g.ctrl.music_state != old_music) ||
            (c->has_volume && g.ctrl.music_volume != old_volume)) device_ctrl_bump_version(&g.ctrl);
        mirror(c->cmd_id, CMD_RESULT_APPLIED, CMD_REASON_NONE);
    }
    return CMD_REASON_NONE;
}

static void execute(const request_t *r, uint32_t now)
{
    const cmd_meta_t *c = &r->cmd;
    int dup = cmd_dedup_check(&g.dedup, c->cmd_id, now);
    app_thresholds_t th = g.th;
    if (dup == 1 || (g.pending && c->cmd_id[0] && !strcmp(c->cmd_id, g.play.cmd.cmd_id))) {
        mirror(c->cmd_id, CMD_RESULT_DUPLICATE, CMD_REASON_NONE);
        return;
    }
    int reason = dup < 0 ? CMD_REASON_INVALID_VALUE : validate_values(c, &th);
    if (reason) {
        mirror(c->cmd_id, CMD_RESULT_REJECTED, reason);
        return;
    }
    if (cmd_meta_deadline_passed(now, c->recv_ms, c->ttl_ms)) {
        mirror(c->cmd_id, CMD_RESULT_EXPIRED, CMD_REASON_EXPIRED);
        return;
    }
    if (c->state_version && (uint32_t)c->state_version != g.ctrl.state_version)
        reason = CMD_REASON_STALE_VERSION;
    else if (!session_live(r->session)) reason = CMD_REASON_BUSY;
    else reason = apply_request(r, th, now);
    if (reason) mirror(c->cmd_id, CMD_RESULT_REJECTED, reason);
}

static int held(key_t *k, int down, uint32_t now, uint32_t duration)
{
    if (!down) {
        k->released = 1;
        k->pressed = k->fired = 0;
    } else if (k->released && !k->pressed) {
        k->since = now;
        k->pressed = 1;
    } else if (k->pressed && !k->fired && now - k->since >= duration) {
        k->fired = 1;
        return 1;
    }
    return 0;
}

static void keys(uint32_t now)
{
    if (held(&g.key0, key0_is_pressed(), now, APP_KEY_LONG_PRESS_MS)) local_lock(APP_LOCK_ARMED, now);
    /* Require a released KEY1 first, then continuous down samples for the full interval. */
    int request = held(&g.key1, key1_is_pressed(), now, APP_KEY1_LONG_PRESS_MS);
    sh_lock();
    if (request) {
        g_sh.pause = 1;
        g.pause_start = now;
        g.pause_warned = 0;
    }
    int start = g_sh.pause && !g_sh.mqtt_busy;
    int delayed = g_sh.pause && !start && now - g.pause_start >= 2000u;
    sh_unlock();
    if (delayed && !g.pause_warned) {
        g.pause_warned = 1;
        notify(AVATAR_EV_ERROR); /* Keep the pause request; never switch over a live worker. */
    }
    if (start) {
        if (provision_service_start(now)) notify(AVATAR_EV_ERROR);
        sh_lock();
        g_sh.pause = 0;
        sh_unlock();
    }
}

/* One decimal; the 12 px digits keep even a negative reading inside the column. */
static void format_reading(char *out, size_t cap, double v, int valid)
{
    if (!valid) {
        snprintf(out, cap, "--");
        return;
    }
    snprintf(out, cap, "%.1f", v);
}

static void render(uint32_t now, int network)
{
    provision_status_t s;
    provision_service_get_status(&s);
    if (s.active || !s.wifi_connected || !s.ip[0]) {
        g.show_ip = 0;
    } else if (g.was_provisioning || (g.show_ip && g.state == APP_LOCK_ALARM)) {
        g.show_ip = 1; /* Pending: time under an alarm does not count. */
    }
    g.was_provisioning = s.active;
    if (g.show_ip == 1 && g.state != APP_LOCK_ALARM) {
        g.show_ip = 2;
        g.ip_start = now;
    } else if (g.show_ip == 2 && now - g.ip_start >= 5000u) {
        g.show_ip = 0;
    }
    display_set_lock_state(g.state, now);
    if (g.state != APP_LOCK_ALARM && (s.active || g.show_ip)) {
        display_set_mode(DISPLAY_MODE_TEXT, now);
        if (s.active) {
            /* Up to 32 SSID bytes and 16 passphrase bytes. Never print them to serial. */
            display_set_text_line(0, s.ap_ssid);
            display_set_text_line(1, strlen(s.ap_ssid) > 16 ? s.ap_ssid + 16 :
                                  s.stage == PROV_TRIAL_CONNECT ? "Trying WiFi" : "Setup AP");
            display_set_text_line(2, s.ap_password);
            display_set_text_line(3, s.ap_ip[0] ? s.ap_ip : "AP starting...");
        } else {
            display_set_text_line(0, "WiFi connected");
            display_set_text_line(1, s.ip);
            display_set_text_line(2, "");
            display_set_text_line(3, s.cloud_ok ? "Cloud online" : "Cloud pending");
        }
    } else {
        char value[16];
        display_set_mode(DISPLAY_MODE_SPLIT, now);
        /* Only temperature and humidity: lines 1 and 2 centre the pair on screen.
         * Clear lines 0 and 3 so provisioning text never lingers after switching. */
        display_set_text_line(0, "");
        format_reading(value, sizeof(value), g.tel.temp_filtered, g.tel.temp_valid);
        display_set_metric(1, "温度", value);
        format_reading(value, sizeof(value), g.tel.humidity, g.tel.temp_valid);
        display_set_metric(2, "湿度", value);
        display_set_text_line(3, "");
    }
    if (g.event != AVATAR_EV_NONE) {
        display_post_event(g.event, now, 600);
        g.event_start = now;
        g.showing_event = 1;
        g.event = AVATAR_EV_NONE;
    } else if (network && (!g.showing_event || now - g.event_start >= 600)) {
        display_post_event(AVATAR_EV_NET_REPORT, now, 600);
    }
    display_tick(now);
}

/* Non-secret boot nonce: use sub-tick startup jitter across driver init,
 * plus a sequence for multiple launches within one board boot. */
int app_monitor_init(void)
{
    static uint32_t launches;
    uint32_t seed = osKernelGetSysTimerCount();
    if (!app_monitor_mqtt_idle()) return -1;
    if (!g_mutex) g_mutex = osMutexNew(NULL);
    if (!g_mutex) return -1;
    memset(&g, 0, sizeof(g));
    memset(&g_sh, 0, sizeof(g_sh));
    g_sample_count = 0;
    g.key0.released = 1;
    g.th = (app_thresholds_t){APP_TEMP_MIN_DEFAULT, APP_TEMP_MAX_DEFAULT, APP_TILT_MAX_DEFAULT,
                              APP_HUMI_MIN_DEFAULT, APP_HUMI_MAX_DEFAULT};
    g.tel.accel_g = g.tel.az = 1;
    algo_movavg_init(&g.temp);
    algo_movavg_init(&g.humi);
    algo_tilt_init(&g.tilt);
    cmd_dedup_init(&g.dedup);
    if (sensor_drv_init()) notify(AVATAR_EV_ERROR); /* SPI panel is independent of I2C. */
    uint32_t now = app_monitor_now_ms();
    seed ^= osKernelGetSysTimerCount() * 2654435761u + now + ++launches;
    device_ctrl_init(&g.ctrl, seed & INT32_MAX, now);
    g.ctrl.music_volume = AUDIO_DEFAULT_VOLUME;
    mirror(NULL, 0, 0);
    display_init(now);
    display_set_mode(DISPLAY_MODE_TEXT, now);
    display_set_lock_state(APP_LOCK_ARMED, now);
    display_set_text_line(0, "STATE:ARMED");
    display_set_text_line(1, "ColdChain v1.0");
    display_set_text_line(2, "Booting...");
    display_set_text_line(3, "");
    display_tick(now);
    sh_lock();
    g_sh.ready = 1;
    sh_unlock();
    return 0;
}

void app_monitor_deinit(void)
{
    /* The entry point stops the producer and audio/provision workers first. */
    if (!app_monitor_mqtt_idle()) return;
    sh_lock();
    memset(&g_sh, 0, sizeof(g_sh));
    sh_unlock();
    (void)buzzer_set(0);
    (void)led_warm_set(0);
    if (APP_FAN_ENABLE) (void)fan_set(0);
    display_post_event(AVATAR_EV_NONE, app_monitor_now_ms(), 0);
    display_set_mode(DISPLAY_MODE_TEXT, 0);
    for (int i = 0; i < APP_OLED_LINES; ++i) display_set_text_line(i, "");
    display_set_lock_state(APP_LOCK_ARMED, 0);
    display_tick(app_monitor_now_ms()); /* Also clear any temporary setup credentials. */
    memset(&g, 0, sizeof(g));
    sensor_drv_deinit();
    /* Keep the single mutex for shell getters even between launches. */
}

int app_monitor_format_post(char *buf, size_t cap, uint32_t id, const app_post_t *post)
{
    if (!buf || !cap || !post) return -1;
    const app_telemetry_t *t = &post->tel;
    char temp[112] = "", accel[80] = "";
    /* Events and resync frames never advance the server sample timestamp. */
    int sample = post->has_sample && !post->ticket && !post->ack.cmd_id[0] && t->temp_valid;
    if (sample) {
        if (!isfinite(t->temp_raw) || !isfinite(t->temp_filtered) || !isfinite(t->humidity)) return -1;
        int n = snprintf(temp, sizeof(temp), "\"temp_raw\":%.2f,\"temp_filtered\":%.2f,\"humidity\":%.2f,",
                         t->temp_raw, t->temp_filtered, t->humidity);
        if (n < 0 || (size_t)n >= sizeof(temp)) return -1;
    }
    if (sample && t->accel_valid) {
        if (!isfinite(t->tilt_angle) || !isfinite(t->accel_g)) return -1;
        int n = snprintf(accel, sizeof(accel), "\"tilt_angle\":%.2f,\"accel_g\":%.2f,", t->tilt_angle, t->accel_g);
        if (n < 0 || (size_t)n >= sizeof(accel)) return -1;
    }
    int n = snprintf(buf, cap,
        "{\"id\":\"%lu\",\"version\":\"%s\",\"params\":{%s%s"
        "\"lock_state\":%d,\"alarm_type\":%d,\"buzzer_on\":%d,\"boot_id\":%lu,\"state_version\":%lu,"
        "\"led_state\":%d,\"fan_state\":%d,\"manual_active\":%d,\"music_state\":%d,"
        "\"music_track_id\":\"%s\",\"music_volume\":%d,\"cmd_id\":\"%s\",\"cmd_result\":%d,\"cmd_reason\":%d},"
        "\"method\":\"thing.event.property.post\"}",
        (unsigned long)id, APP_ALIYUN_MQTT_VERSION, temp, accel, t->lock_state, t->alarm_type, t->buzzer_on,
        (unsigned long)t->boot_id, (unsigned long)t->state_version, t->led_state, t->fan_state, t->manual_active,
        t->music_state, t->music_track_id, t->music_volume, post->ack.cmd_id, post->ack.result, post->ack.reason);
    return n > 0 && (size_t)n < cap ? n : -1;
}

static void offline_report(void)
{
    static uint32_t id;
    char payload[1024];
    app_post_t snapshot = {0};
    app_monitor_get_telemetry(&snapshot.tel);
    snapshot.has_sample = g.real_sample;
    int n = app_monitor_format_post(payload, sizeof(payload), ++id, &snapshot);
    if (n > 0) printf("[coldchain/pub][offline][%d] %s\r\n", n, payload);
}

void app_monitor_task(void *arg)
{
    (void)arg;
    uint32_t last_report = app_monitor_now_ms();
    uint32_t last_sample = last_report - APP_TICK_MS * APP_SAMPLE_DIV;
    for (;;) {
        uint32_t start = app_monitor_now_ms();
        keys(start);
        provision_service_tick(start);
        signoff_tick(start);
        if (start - last_sample >= APP_TICK_MS * APP_SAMPLE_DIV) {
            last_sample = start;
            monitor_sample(start);
        }
        uint32_t now = app_monitor_now_ms();
        sync_music();
        advance_outputs(now);
        check_play(now);
        request_t request;
        if (take_request(&request)) execute(&request, now);
        audio_service_tick(now);
        sync_music();
        check_play(app_monitor_now_ms());
        mirror(NULL, 0, 0);
        sh_lock();
        int network = g_sh.net_event;
        g_sh.net_event = 0;
        sh_unlock();
        render(now, network);
        if (last_sample == start && now - last_report >= APP_REPORT_PERIOD_MS) {
            last_report = now;
            if (!iot_mqtt_is_connected()) offline_report();
        }
        uint32_t elapsed = app_monitor_now_ms() - start;
        uint32_t delay = elapsed >= APP_TICK_MS ? 1 : APP_TICK_MS - elapsed;
        osDelay((delay * osKernelGetTickFreq() + 999u) / 1000u);
    }
}


void app_monitor_get_telemetry(app_telemetry_t *out)
{
    if (out == NULL) {
        return;
    }
    sh_lock();
    *out = g_sh.tel;
    sh_unlock();
}

void app_monitor_get_thresholds(app_thresholds_t *out)
{
    if (out == NULL) {
        return;
    }
    sh_lock();
    *out = g_sh.th;
    sh_unlock();
}

static int local_cmd(cmd_meta_t *cmd)
{
    cmd->recv_ms = app_monitor_now_ms();
    return enqueue(cmd, 0);
}

int app_monitor_cmd_lock(int value)
{
    if (value != APP_CMD_LOCK_REARM && value != APP_CMD_LOCK_UNLOCK) return -1;
    cmd_meta_t cmd;
    cmd_meta_reset(&cmd);
    cmd.has_lock = 1;
    cmd.lock_value = value;
    return local_cmd(&cmd);
}

int app_monitor_cmd_buzzer(int value)
{
    if ((unsigned)value > 1) return -1;
    cmd_meta_t cmd;
    cmd_meta_reset(&cmd);
    cmd.has_buzzer = 1;
    cmd.buzzer = value;
    return local_cmd(&cmd);
}

int app_monitor_set_temp_min(double v)
{
    if (!cmd_meta_valid_temp(v)) return -1;
    app_thresholds_t th;
    app_monitor_get_thresholds(&th);
    if (v >= th.temp_max) return -2;
    cmd_meta_t cmd;
    cmd_meta_reset(&cmd);
    cmd.has_temp_min = 1;
    cmd.temp_min = v;
    return local_cmd(&cmd);
}

int app_monitor_set_temp_max(double v)
{
    if (!cmd_meta_valid_temp(v)) return -1;
    app_thresholds_t th;
    app_monitor_get_thresholds(&th);
    if (v <= th.temp_min) return -2;
    cmd_meta_t cmd;
    cmd_meta_reset(&cmd);
    cmd.has_temp_max = 1;
    cmd.temp_max = v;
    return local_cmd(&cmd);
}

int app_monitor_set_tilt_max(double v)
{
    if (!cmd_meta_valid_tilt(v)) return -1;
    cmd_meta_t cmd;
    cmd_meta_reset(&cmd);
    cmd.has_tilt_max = 1;
    cmd.tilt_max = v;
    return local_cmd(&cmd);
}

int app_monitor_consume_report_flag(void)
{
    sh_lock();
    int flag = g_sh.report_flag;
    g_sh.report_flag = 0;
    sh_unlock();
    return flag;
}

void app_monitor_debug_inject(int enable)
{
    sh_lock();
    g_sh.debug = !!enable;
    sh_unlock();
    printf("[coldchain/mon] debug inject %s\r\n", enable ? "ON" : "OFF");
}
