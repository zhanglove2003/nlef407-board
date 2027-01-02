/* Host-only wire regression. Build from firmware/; no SDK, credentials or broker.
 * gcc -std=c99 -Wall -Wextra -Werror -O2 -ffunction-sections -fdata-sections \
 *   -Wl,--gc-sections -I. -Iinclude -Ialgo -Istubs host_test/test_mqtt_reject.c \
 *   cmd_meta.c device_ctrl.c algo/algo_core.c -lm -o test_mqtt_reject
 */
#include "cmsis_os2.h"

/* The minimal CMSIS host header omits these kernel clock functions. */
static uint32_t ticks_ms = 100;
static void (*tick_hook)(void);
static uint32_t osKernelGetTickFreq(void) { return 1000; }
static uint32_t osKernelGetTickCount(void)
{
    if (tick_hook) {
        void (*hook)(void) = tick_hook;
        tick_hook = NULL;
        hook();
    }
    return ticks_ms;
}
static uint32_t osKernelGetSysTimerCount(void) { return 0; }
static int32_t osKernelLock(void) { return 0; }
static int32_t osKernelUnlock(void) { return 0; }

/* Use the real private parser, dispatcher, monitor FIFO, executor and ack FIFO.
 * Garbage-collect uncalled hardware/task entry points instead of exporting internals. */
#define MQTT_REJECT_HOST_TEST 1
/* Keep the placeholder topic names within the vendor 64-byte limit. */
#include "../device_triples.example.h"
#undef ALIYUN_PRODUCT_KEY
#undef ALIYUN_DEVICE_NAME
#define ALIYUN_PRODUCT_KEY "test"
#define ALIYUN_DEVICE_NAME "node"
#include "../iot_mqtt.c"
#include "../app_monitor.c"

static int passes, failures;
static char replies[RX_SLOTS + REJ_SLOTS][ID_CAP + 48];
static int reply_count, led_writes;

#define CHECK(expr) do { \
    if (expr) ++passes; \
    else { ++failures; printf("FAIL line %d: %s\n", __LINE__, #expr); } \
} while (0)

osStatus_t osDelay(uint32_t ticks) { ticks_ms += ticks; return osOK; }
osStatus_t osMutexAcquire(osMutexId_t m, uint32_t ms) { (void)m; (void)ms; return osOK; }
osStatus_t osMutexRelease(osMutexId_t m) { (void)m; return osOK; }
int provision_service_connected(void) { return 1; }
int provision_service_active(void) { return 0; }
int led_warm_set(int on) { (void)on; ++led_writes; return 0; }
int fan_set(int on) { (void)on; return 0; }
int buzzer_set(int on) { (void)on; return 0; }
int buzzer_get(void) { return 0; }
int audio_service_play_prompt(int id) { (void)id; return 0; }
int audio_service_music_state(void) { return 0; }
int audio_service_volume(void) { return 80; }
const char *audio_service_track_id(void) { return ""; }
void audio_service_on_prompt_done(void) {}
int audio_service_set_volume(int v) { (void)v; return 0; }
int audio_service_music_cmd(int cmd, const char *track, int volume, uint32_t now)
{
    (void)cmd; (void)track; (void)volume; (void)now;
    return 0;
}

/* The fake scheduler saves the real entry point. In the first publish we
 * simulate preemption by shell exit, then let the same worker resume. */
static void (*scheduled)(void *);
static MQTT_CLI_Handle fake_handle;
static int starts, connects, subscriptions, posts, disconnects, deinits;
static int fail_disconnect, retry_seen;
static uint32_t release_start;

osThreadId_t osThreadNew(void (*entry)(void *), void *arg, const osThreadAttr_t *attr)
{
    (void)arg;
    (void)attr;
    scheduled = entry;
    ++starts;
    return &fake_handle;
}

int provision_service_boot_connect(uint32_t now) { (void)now; return 0; }
int provision_service_wait_connected(uint32_t ms) { (void)ms; return 0; }

int aliyun_build_mqtt_auth(const char *key, const char *name, const char *secret,
                           const char *ts, const char *region, char *client, size_t client_n,
                           char *user, size_t user_n, char *pass, size_t pass_n,
                           char *host, size_t host_n)
{
    (void)key; (void)name; (void)secret; (void)ts; (void)region;
    (void)client_n; (void)user_n; (void)pass_n; (void)host_n;
    client[0] = user[0] = pass[0] = host[0] = 0;
    return 0;
}

MQTT_CLI_Handle *MqttApiInit(void) { return &fake_handle; }
int MqttApiConnect(MQTT_CLI_Handle *h, MQTT_CONNE_T *conn, int timeout)
{
    (void)h; (void)conn; (void)timeout;
    ++connects;
    return MQTT_STATUS_SUCCESS;
}

int MqttApiSubscribe(MQTT_CLI_Handle *h, MQTT_SUB_T *sub)
{
    (void)h; (void)sub;
    ++subscriptions;
    return MQTT_STATUS_SUCCESS;
}

static int delayed_release(void)
{
    if (ticks_ms - release_start < MQTT_CLEANUP_WAIT_MS + 2 * APP_MQTT_TASK_TICK_MS) {
        return MQTT_STATUS_DISCONN_FAILED;
    }
    /* This can only be reached on a subsequent cleanup window. */
    ++retry_seen;
    CHECK(!g_running && iot_mqtt_worker_alive() && g_mqtt == &fake_handle);
    CHECK(g_sh.mqtt_busy && !app_monitor_mqtt_idle());
    CHECK(iot_mqtt_start() == -2 && !g_running);
    return MQTT_STATUS_SUCCESS;
}

int MqttApiIsonline(MQTT_CLI_Handle *h) { (void)h; return MQTT_STATUS_IS_ONLINE; }
int MqttApiDisconnect(MQTT_CLI_Handle *h)
{
    (void)h;
    ++disconnects;
    return fail_disconnect ? delayed_release() : MQTT_STATUS_SUCCESS;
}

int MqttApiDeinit(MQTT_CLI_Handle *h)
{
    (void)h;
    ++deinits;
    return fail_disconnect ? MQTT_STATUS_SUCCESS : delayed_release();
}

int MqttApiPublish(MQTT_CLI_Handle *h, MQTT_PUB_T *pub)
{
    (void)h;
    if (!strcmp(pub->pub_topic, g_topic_post)) {
        ++posts;
        uint32_t before = ticks_ms;
        iot_mqtt_stop();
        CHECK(ticks_ms - before == MQTT_EXIT_WAIT_MS);
        CHECK(g_sh.mqtt_busy && !g_running && !app_monitor_mqtt_idle());
        CHECK(iot_mqtt_start() == -2);
        release_start = ticks_ms;
        return MQTT_STATUS_SUCCESS;
    }
    if (strcmp(pub->pub_topic, "test/set_reply") || reply_count >= RX_SLOTS + REJ_SLOTS ||
        pub->len <= 0 || (size_t)pub->len >= sizeof(replies[0])) return MQTT_STATUS_PUB_FAILED;
    memcpy(replies[reply_count], pub->data, (size_t)pub->len);
    replies[reply_count++][pub->len] = 0;
    return MQTT_STATUS_SUCCESS;
}

static int matches(const char *id, int code)
{
    char expected[sizeof(replies[0])];
    int hits = 0;
    int n = snprintf(expected, sizeof(expected), "{\"id\":%s,\"code\":%d,\"data\":{}}", id, code);
    if (n <= 0 || (size_t)n >= sizeof(expected)) return -1;
    for (int i = 0; i < reply_count; ++i) hits += !strcmp(replies[i], expected);
    return hits;
}

static void reset_session(void)
{
    reply_count = led_writes = 0;
    g_in = g_out = g_rej_in = g_rej_out = g_dropped = 0;
    g_lost = 0;
    g_epoch = g_online = g_running = 1;
    memset(&g, 0, sizeof(g));
    memset(&g_sh, 0, sizeof(g_sh));
    device_ctrl_init(&g.ctrl, 42, 100);
    g.th.temp_min = 2;
    g.th.temp_max = 30;
    g.th.tilt_max = 35;
    g_sh.ready = 1;
    CHECK(app_monitor_mqtt_begin());
    memcpy(g_topic_set_reply, "test/set_reply", sizeof("test/set_reply"));
}

static void receive(const char *text, int retained)
{
    MQTTMessage m = {.payloadlen = strlen(text), .retained = retained};
    MessageData md = {.message = &m};
    /* Paho owns this buffer only until callback return. No trailing NUL. */
    m.payload = malloc(m.payloadlen);
    if (!m.payload) abort();
    memcpy(m.payload, text, m.payloadlen);
    property_set_callback(&md);
    free(m.payload);
}

/* Each retained/malformed frame with a usable envelope ID gets one 400. */
static void rejected(const char *text, const char *id, int retained)
{
    reset_session();
    receive(text, retained);
    CHECK(dispatch() == 0);
    CHECK(dispatch() == 0);
    CHECK(!g_sh.count && !g_sh.used && !led_writes);
    if (id) {
        CHECK(reply_count == 1 && matches(id, 400) == 1 && !g_dropped);
    } else {
        CHECK(!reply_count && g_dropped == 1);
    }
}

static const char valid[] = "{\"id\":90,\"params\":{\"cmd_id\":\"led_1\",\"cmd_led\":1}}";

static void test_envelope(void)
{
    rejected("{\"id\":90,\"params\":{\"cmd_led\":1}}", "90", 0);
    rejected("{\"id\":90,\"params\":{\"cmd_id\":\"\",\"cmd_led\":1}}", "90", 0);
    rejected("{\"id\":90,\"params\":{\"cmd_id\":\"bad.id\",\"cmd_led\":1}}", "90", 0);
    rejected("{\"id\":90,\"params\":{\"cmd_id\":\"0123456789abcdef0123456789abcdef0\",\"cmd_led\":1}}", "90", 0);
    rejected("{\"id\":90,\"params\":{\"cmd_id\":1,\"cmd_led\":1}}", "90", 0);
    rejected("{\"id\":90,\"params\":{\"cmd_id\":\"a\",\"cmd_id\":\"b\",\"cmd_led\":1}}", "90", 0);
    rejected("{\"id\":90,\"params\":{\"cmd_id\":\"a\"}}", "90", 0);
    rejected("{\"id\":90,\"params\":{\"cmd_led\":1,}}", "90", 0);
    rejected("{\"id\":90,\"params\":{\"cmd_id\":\"a\",\"cmd_led\":1}}junk", "90", 0);
    rejected("{\"id\":90,\"params\":{\"nested\":{\"cmd_id\":\"x\"},\"cmd_led\":1}}", "90", 0);
    rejected("{\"id\":90,\"cmd_id\":\"x\",\"params\":{\"cmd_led\":1}}", "90", 0);
    rejected("{\"params\":[],\"id\":\"late\"}", "\"late\"", 0);
    rejected("{\"params\":{\"id\":\"nested\",\"cmd_led\":1,},\"id\":\"after\"}", "\"after\"", 0);
    rejected(valid, "90", 1);
    rejected("{\"params\":{\"cmd_id\":\"led_1\",\"cmd_led\":1}}", NULL, 0);
    rejected("{\"id\":false,\"params\":{\"cmd_id\":\"led_1\",\"cmd_led\":1}}", NULL, 0);
    rejected("{\"params\":{\"id\":90,\"cmd_led\":1,}}", NULL, 0);
}

static void test_monitor_gate(void)
{
    cmd_meta_t cmd;
    request_t req;
    reset_session();
    cmd_meta_reset(&cmd);
    cmd.has_led = cmd.led = 1;
    CHECK(app_monitor_submit_cmd(&cmd) != 0);
    memcpy(cmd.cmd_id, "bad.id", sizeof("bad.id"));
    CHECK(app_monitor_submit_cmd(&cmd) != 0);
    memset(cmd.cmd_id, 'x', sizeof(cmd.cmd_id));
    CHECK(app_monitor_submit_cmd(&cmd) != 0);
    CHECK(!take_request(&req));
    CHECK(app_monitor_cmd_lock(APP_CMD_LOCK_UNLOCK) == 0);
    if (!take_request(&req)) { CHECK(0); return; }
    CHECK(!req.session && !req.cmd.cmd_id[0]);
    execute(&req, 100);
    CHECK(g.state == APP_LOCK_UNLOCKED && !g_sh.used && !reply_count);
}

static void terminal(const char *text, int result, int reason)
{
    request_t req;
    app_post_t post;
    receive(text, 0);
    CHECK(dispatch() == 0);
    CHECK(reply_count == 1 && matches("90", 200) == 1);
    if (!take_request(&req)) { CHECK(0); return; }
    CHECK(req.session && !g_sh.count);
    execute(&req, 100);
    CHECK(app_monitor_peek_post(&post) == 1);
    CHECK(!strcmp(post.ack.cmd_id, "led_1") && post.ack.result == result && post.ack.reason == reason);
    app_monitor_post_sent(&post);
    CHECK(!app_monitor_peek_post(&post));
    reply_count = 0;
}

static void test_execution(void)
{
    reset_session();
    terminal(valid, CMD_RESULT_APPLIED, CMD_REASON_NONE);
    CHECK(g.tel.led_state == 1 && led_writes == 1);
    terminal(valid, CMD_RESULT_DUPLICATE, CMD_REASON_NONE);
    CHECK(led_writes == 1);
    reset_session();
    terminal("{\"id\":90,\"params\":{\"cmd_id\":\"led_1\",\"cmd_led\":3}}",
             CMD_RESULT_REJECTED, CMD_REASON_INVALID_VALUE);
    CHECK(!led_writes);
    reset_session();
    terminal("{\"id\":90,\"params\":{\"cmd_id\":\"led_1\",\"cmd_music\":1}}",
             CMD_RESULT_REJECTED, CMD_REASON_NO_TRACK);
}

static void burst(int count, int pause, int stale)
{
    char frame[160], id[16];
    reset_session();
    for (int i = 0; i < count; ++i) {
        snprintf(frame, sizeof(frame), "{\"params\":{\"id\":99,\"cmd_id\":\"led_%d\",\"cmd_led\":1},\"id\":\"%d\"}", i, i);
        receive(frame, 0);
    }
    CHECK(g_in - g_out == 4);
    CHECK(g_rej_in - g_rej_out == (count > 12 ? 8u : (unsigned)count - 4));
    if (stale) ++g_epoch;
    if (pause) {
        g_sh.pause = 1;
        CHECK(!mqtt_cleanup());
    } else {
        /* Exhaust the monitor ack budget independently of the RX rings. */
        g_sh.used = APP_ACK_QUEUE_DEPTH;
        for (int i = 0; i < RX_SLOTS; ++i) CHECK(dispatch() == 0);
    }
    CHECK(!g_sh.count && !led_writes && g_in == g_out && g_rej_in == g_rej_out);
    CHECK(g_dropped == (stale ? (unsigned)count : count > 12 ? (unsigned)count - 12 : 0));
    CHECK(reply_count == (stale ? 0 : count > 12 ? 12 : count));
    for (int i = 0; i < reply_count; ++i) {
        snprintf(id, sizeof(id), "\"%d\"", i);
        CHECK(matches(id, 400) == 1);
    }
}

static void test_pressure(void)
{
    reset_session();
    g_sh.count = APP_CMD_QUEUE_DEPTH;
    receive(valid, 0);
    CHECK(!dispatch() && reply_count == 1 && matches("90", 400) == 1);
    CHECK(g_sh.count == APP_CMD_QUEUE_DEPTH);
    reset_session();
    receive(valid, 0);
    g_sh.pause = 1;
    CHECK(!dispatch() && reply_count == 1 && matches("90", 400) == 1 && !g_sh.count);
    burst(5, 0, 0);
    burst(12, 0, 0);
    burst(17, 0, 0);
    burst(12, 1, 0);
    burst(12, 0, 1);
}

/* Exercise the same non-executable envelope in a free slot and after four
 * pending frames. The latter must not depend on spare payload slots. */
static void id_pair(const char *text, const char *id)
{
    rejected(text, id, 0);
    reset_session();
    for (int i = 0; i < RX_SLOTS; ++i) receive("{\"id\":\"fill\"}", 0);
    receive(text, 0);
    CHECK(g_in - g_out == RX_SLOTS && g_rej_in - g_rej_out == (unsigned)(id != NULL));
    for (int i = 0; i < RX_SLOTS; ++i) CHECK(!dispatch());
    CHECK(matches("\"fill\"", 400) == RX_SLOTS && !g_sh.count && !g_sh.used);
    if (id) {
        CHECK(!g_dropped && reply_count == RX_SLOTS + 1 && matches(id, 400) == 1);
    } else {
        CHECK(g_dropped == 1 && reply_count == RX_SLOTS);
    }
}

static void test_id_parity(void)
{
    static const struct { const char *literal; int valid; } ids[] = {
        {"\"\"", 0}, {"0", 1}, {"917", 1}, {"-1", 0}, {"-0", 0}, {"01", 0},
        {"+2", 0}, {"2.0", 0}, {"2e3", 0}, {"null", 0}, {"false", 0}, {"[]", 0},
        {"\"A\\n\\\"B\\u0041\"", 1}, {"\"bad\\q\"", 0}, {"\"bad\\u00xz\"", 0},
    };
    char frame[180], literal[ID_CAP + 1];
    for (size_t i = 0; i < sizeof(ids) / sizeof(ids[0]); ++i) {
        snprintf(frame, sizeof(frame), "{\"id\": %s ,\"params\":{\"cmd_led\":1}}", ids[i].literal);
        id_pair(frame, ids[i].valid ? ids[i].literal : NULL);
    }
    const int lengths[] = {49, 95, 96};
    for (size_t i = 0; i < sizeof(lengths) / sizeof(lengths[0]); ++i) {
        int n = lengths[i];
        for (int quoted = 0; quoted <= 1; ++quoted) {
            memset(literal, quoted ? 'x' : '7', (size_t)n);
            if (quoted) literal[0] = literal[n - 1] = '"';
            literal[n] = 0;
            snprintf(frame, sizeof(frame), "{\"params\":{},\"id\":%s}", literal);
            id_pair(frame, n < 96 ? literal : NULL);
        }
    }
    id_pair("{\"params\":{\"id\":2,\"cmd_id\":\"xyz\",\"cmd_led\":1}}", NULL);
    id_pair("{\"id\":01,\"params\":{\"cmd_id\":\"a\",\"cmd_led\":1}}", NULL);
    id_pair("{\"params\":[],\"id\":\"late\"}", "\"late\"");
}

/* Called by the tick stub after the callback sampled its old epoch. */
static void pause_during_callback(void)
{
    g_sh.pause = 1;
    CHECK(!mqtt_cleanup());
    CHECK(!g_epoch && !g_sh.mqtt_busy && g_in == g_out && g_rej_in == g_rej_out);
    g_sh.pause = 0;
    CHECK(app_monitor_mqtt_begin());
    g_epoch = 2;
    g_online = 1;
}

static void test_callback_interleaving(void)
{
    for (int full = 0; full <= 1; ++full) {
        reset_session();
        if (full) {
            for (int i = 0; i < RX_SLOTS; ++i) receive("{\"id\":1}", 0);
        }
        tick_hook = pause_during_callback;
        receive(valid, 0);
        CHECK(!tick_hook && !dispatch());
        CHECK(g_epoch == 2 && g_dropped == 1 && g_in == g_out && g_rej_in == g_rej_out);
        CHECK(!g_sh.count && !matches("90", 200) && !matches("90", 400));
        CHECK(reply_count == full * RX_SLOTS);
    }

    reset_session();
    receive(valid, 0);
    ++g_epoch;
    CHECK(!dispatch() && !reply_count && g_dropped == 1 && !g_sh.count);

    /* Pause cannot truncate a producer between its final check and store. */
    reset_session();
    g_sh.pause = 1;
    g_rx_gate = 1;
    CHECK(mqtt_cleanup() == -1 && g_epoch && g_sh.mqtt_busy);
    g_rx_gate = 0;
    receive(valid, 0);
    CHECK(!mqtt_cleanup() && !g_sh.mqtt_busy && matches("90", 400) == 1);

    reset_session();
    for (int i = 0; i < RX_SLOTS + 1; ++i) receive(valid, 0);
    g_lost = 1;
    CHECK(!mqtt_cleanup() && !reply_count && g_dropped == RX_SLOTS + 1);
    CHECK(g_in == g_out && g_rej_in == g_rej_out);
}

static void test_stop_retry_restart(void)
{
    /* A legitimate worker, not a test-side write, must clear mqtt_busy. */
    reset_session();
    CHECK(!mqtt_cleanup() && app_monitor_mqtt_idle());
    g_running = 0;
    for (int round = 1; round <= 2; ++round) {
        fail_disconnect = round == 1;
        disconnects = deinits = retry_seen = 0;
        CHECK(iot_mqtt_start() == 0 && iot_mqtt_worker_alive());
        CHECK(!app_monitor_mqtt_idle() && !g_sh.mqtt_busy); /* Before begin. */
        CHECK(iot_mqtt_start() == 0 && starts == round);
        if (!scheduled) { CHECK(0); return; }
        scheduled(NULL);
        scheduled = NULL;
        CHECK(retry_seen == 1 && ticks_ms - release_start > MQTT_CLEANUP_WAIT_MS);
        CHECK(starts == round && connects == round && subscriptions == round && posts == round);
        CHECK(fail_disconnect ? disconnects > 1 && deinits == 1 : disconnects == 1 && deinits > 1);
        CHECK(!g_mqtt && !g_epoch && !g_online && !g_running);
        CHECK(!iot_mqtt_worker_alive() && !g_sh.mqtt_busy && app_monitor_mqtt_idle());
    }
}

int main(void)
{
    test_envelope();
    test_monitor_gate();
    test_execution();
    test_pressure();
    test_id_parity();
    test_callback_interleaving();
    test_stop_retry_restart();
    printf("==== SUMMARY: PASS=%d FAIL=%d ====\n", passes, failures);
    return failures != 0;
}
