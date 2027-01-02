/* Paho only enqueues. MQTT task owns parsing, replies and publication. */
#include "iot_mqtt.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Only cloud auth. Wi-Fi is owned by provision_service. */
#if defined(MQTT_REJECT_HOST_TEST)
#include "device_triples.example.h"
#elif defined(__has_include)
#if __has_include("device_triples.h")
#include "device_triples.h"
#else
#include "device_triples.example.h"
#endif
#else
#include "device_triples.h"
#endif

#ifndef ALIYUN_REGION_ID
#define ALIYUN_REGION_ID "cn-shanghai"
#endif

#include "app_config.h"
#include "app_monitor.h"
#include "aliyun_auth.h"
#include "cmsis_os2.h"
#include "hdf_log.h"
#include "mqtt_api.h"

#include "cmd_meta.h"
#include "provision_service.h"

#define MQTT_TAG "[coldchain/mqtt]"
#define TOPIC_BUF_SIZE  192
#define MQTT_TASK_STACK  APP_MQTT_PUB_TASK_STACK

#ifndef MQTT_EXIT_WAIT_MS
#define MQTT_EXIT_WAIT_MS 2000u
#endif
#ifndef MQTT_CLEANUP_WAIT_MS
#define MQTT_CLEANUP_WAIT_MS 1000u
#endif
#ifndef MQTT_ONLINE_WAIT_MS
#define MQTT_ONLINE_WAIT_MS APP_MQTT_CONNECT_TIMEOUT_MS
#endif

/* 阿里云物模型主题相对后缀 */
#define ALINK_TOPIC_PROP_POST     "thing/event/property/post"
#define ALINK_TOPIC_PROP_SET      "thing/service/property/set"
#define ALINK_TOPIC_PROP_SET_REPLY "thing/service/property/set_reply"

/* Single Paho producer, MQTT worker consumer. Overload keeps only the
 * envelope ID for a 400, independently of the four full payload slots. */
enum { RX_SLOTS = 4, RX_LIMIT = 768, ID_CAP = 96, JSON_DEPTH = 5, JSON_KEYS = 24 };
enum { REJ_SLOTS = 8 };
typedef struct {
    uint32_t received, epoch;
    int reject;
    char text[MQTT_CLI_RECV_BUF_SIZE];
} rx_t;

typedef struct {
    uint32_t epoch;
    char id[ID_CAP]; /* JSON literal including quotes, never truncated */
} reject_t;

static reject_t g_reject[REJ_SLOTS];
static unsigned g_rej_in, g_rej_out;
static rx_t g_rx[RX_SLOTS];
static unsigned g_in, g_out, g_dropped;
static uint32_t g_epoch, g_msg_id;
static int g_running, g_alive, g_online, g_lost, g_publish_now;
static MQTT_CLI_Handle *g_mqtt;
static enum { HANDLE_RELEASE, HANDLE_STARTING, HANDLE_ACTIVE, HANDLE_STOPPING } g_phase;
/* Connect and publish never overlap; keep them off the 4 KiB stack. */
static union { MQTT_CONNE_T connect; MQTT_PUB_T publish; } g_tx;
static char g_topic_post[TOPIC_BUF_SIZE];
static char g_topic_set[TOPIC_BUF_SIZE];
static char g_topic_set_reply[TOPIC_BUF_SIZE];
static char g_client_id[160];
static char g_username[160];
static char g_password[96];
static char g_mqtt_host[128];

#define LOAD(x) __atomic_load_n(&(x), __ATOMIC_ACQUIRE)
#define STORE(x, v) __atomic_store_n(&(x), (v), __ATOMIC_RELEASE)

/* 安全拷贝字符串到定长缓冲区，拒绝截断 */
static int copy_checked(char *dst, size_t dst_size, const char *src)
{
    size_t len;

    if (dst == NULL || src == NULL || dst_size == 0) {
        return -1;
    }
    len = strlen(src);
    if (len >= dst_size) {
        return -1;
    }
    memcpy(dst, src, len + 1);
    return 0;
}

static int build_topics(void)
{
    int n;

    n = snprintf(g_topic_post, sizeof(g_topic_post), "/sys/%s/%s/%s",
                 ALIYUN_PRODUCT_KEY, ALIYUN_DEVICE_NAME, ALINK_TOPIC_PROP_POST);
    if (n <= 0 || (size_t)n >= sizeof(g_topic_post) || n >= MQTT_PUB_TOPIC_SIZE) {
        HDF_LOGE("%s topic post too long (%d >= %d)", MQTT_TAG, n, MQTT_PUB_TOPIC_SIZE);
        return -1;
    }
    n = snprintf(g_topic_set, sizeof(g_topic_set), "/sys/%s/%s/%s",
                 ALIYUN_PRODUCT_KEY, ALIYUN_DEVICE_NAME, ALINK_TOPIC_PROP_SET);
    if (n <= 0 || (size_t)n >= sizeof(g_topic_set) || n >= MQTT_SUB_TOPIC_SIZE) {
        HDF_LOGE("%s topic set too long (%d >= %d)", MQTT_TAG, n, MQTT_SUB_TOPIC_SIZE);
        return -1;
    }
    n = snprintf(g_topic_set_reply, sizeof(g_topic_set_reply), "/sys/%s/%s/%s",
                 ALIYUN_PRODUCT_KEY, ALIYUN_DEVICE_NAME, ALINK_TOPIC_PROP_SET_REPLY);
    if (n <= 0 || (size_t)n >= sizeof(g_topic_set_reply) || n >= MQTT_PUB_TOPIC_SIZE) {
        HDF_LOGE("%s set_reply topic overflow", MQTT_TAG);
        return -1;
    }
    return 0;
}

/* Shared by the parser and the bounded overflow scan. Paho payloads are
 * not NUL-terminated; even a trailing escape must stay inside the span. */
static const char *quoted_end(const char *p, const char *limit)
{
    if (p == limit || *p++ != '"') return NULL;
    while (p < limit) {
        unsigned char ch = (unsigned char)*p++;
        if (ch == '"') return p;
        if (ch < 32) return NULL;
        if (ch != '\\') continue;
        if (p == limit || !*p) return NULL;
        char esc = *p++;
        if (esc == 'u') {
            for (int i = 0; i < 4; ++i) {
                if (p == limit || !isxdigit((unsigned char)*p++)) return NULL;
            }
        } else if (esc != '"' && esc != '\\' && !strchr("/bfnrt", esc)) return NULL;
    }
    return NULL;
}

static const char *skip_ws(const char *p, const char *limit)
{
    while (p < limit && *p && strchr(" \r\n\t", *p)) ++p;
    return p;
}

/* Single reply-address rule for both rings, even for malformed params.
 * Preserve a nonempty JSON string or canonical unsigned integer verbatim.
 * Never promote params.id or quoted payload text to the platform ID. */
static int envelope_id(const char *p, size_t len, char id[ID_CAP])
{
    const char *limit = p + len;
    id[0] = 0;
    p = skip_ws(p, limit);
    if (p == limit || *p++ != '{') return -1;
    int depth = 1;
    while (p < limit && *p && depth) {
        if (*p != '"') {
            if (*p == '{' || *p == '[') ++depth;
            if (*p == '}' || *p == ']') --depth;
            ++p;
            continue;
        }
        const char *key = p;
        p = quoted_end(p, limit);
        if (!p) return -1;
        if (depth != 1 || p - key != 4 || memcmp(key, "\"id\"", 4)) continue;
        p = skip_ws(p, limit);
        if (p == limit || *p != ':') continue;
        p = skip_ws(p + 1, limit);
        if (p == limit) return -1;
        const char *begin = p;
        if (*p == '"') {
            p = quoted_end(p, limit);
            if (!p || p - begin <= 2) return -1;
        } else {
            while (p < limit && *p >= '0' && *p <= '9') ++p;
            if (p == begin || (*begin == '0' && p - begin > 1)) return -1;
        }
        size_t n = (size_t)(p - begin);
        p = skip_ws(p, limit);
        if (n >= ID_CAP || p == limit || (*p != ',' && *p != '}')) return -1;
        memcpy(id, begin, n);
        id[n] = 0;
        return 0;
    }
    return -1;
}

static void dropped(unsigned count)
{
    (void)__atomic_fetch_add(&g_dropped, count, __ATOMIC_RELAXED);
}

/* Serialize closing the epoch with publishing either producer index. The
 * callback never waits; the worker only holds this gate for the exchange,
 * never while draining, sleeping or calling the SDK. */
static unsigned g_rx_gate;

static int rx_open(uint32_t epoch)
{
    return epoch && LOAD(g_epoch) == epoch && LOAD(g_running) && !LOAD(g_lost);
}

static int ingest(MQTTMessage *m, uint32_t epoch, uint32_t received)
{
    unsigned in = LOAD(g_in), used = in - LOAD(g_out);
    if (!m || !m->payload || !m->payloadlen) return -1;
    if (m->payloadlen >= sizeof(g_rx[0].text) || used >= RX_SLOTS) {
        unsigned next = LOAD(g_rej_in);
        if (next - LOAD(g_rej_out) >= REJ_SLOTS) return -1;
        reject_t *rej = &g_reject[next % REJ_SLOTS];
        size_t len = m->payloadlen;
        if (len > sizeof(g_rx[0].text)) len = sizeof(g_rx[0].text);
        if (envelope_id(m->payload, len, rej->id)) return -1;
        rej->epoch = epoch;
        if (!rx_open(epoch)) return -1;
        STORE(g_rej_in, next + 1);
        return 0;
    }
    rx_t *r = &g_rx[in % RX_SLOTS];
    r->received = received;
    r->epoch = epoch;
    r->reject = m->retained || m->payloadlen > RX_LIMIT;
    memcpy(r->text, m->payload, m->payloadlen);
    r->text[m->payloadlen] = 0;
    if (memchr(r->text, 0, m->payloadlen)) r->reject = 1;
    if (!rx_open(epoch)) return -1;
    STORE(g_in, in + 1);
    return 0;
}

static void property_set_callback(MessageData *md)
{
    uint32_t epoch = LOAD(g_epoch);
    if (!epoch) {
        dropped(1);
        return;
    }
    uint32_t received = app_monitor_now_ms();
    if (__atomic_exchange_n(&g_rx_gate, 1, __ATOMIC_ACQ_REL)) {
        dropped(1);
        return;
    }
    if (!rx_open(epoch) || ingest(md ? md->message : NULL, epoch, received)) dropped(1);
    STORE(g_rx_gate, 0);
}

/* Validate skipped values too. Spans never outlive the RX slot. */
typedef struct {
    const char *begin, *end;
} span_t;

typedef struct {
    const char *p, *limit;
    span_t keys[JSON_DEPTH][JSON_KEYS];
    cmd_meta_t cmd;
    int params, invalid;
} parser_t;

static void spaces(parser_t *j)
{
    j->p += strspn(j->p, " \r\n\t");
}

static int equal(span_t s, const char *word)
{
    size_t len = (size_t)(s.end - s.begin);
    return strlen(word) == len && !memcmp(s.begin, word, len);
}

static int string_value(parser_t *j)
{
    const char *end = quoted_end(j->p, j->limit);
    if (!end) return -1;
    j->p = end;
    return 0;
}

static int digits(parser_t *j)
{
    size_t n = strspn(j->p, "0123456789");
    j->p += n;
    return n ? 0 : -1;
}

static int number(parser_t *j)
{
    if (*j->p == '-') ++j->p;
    if (*j->p == '0') ++j->p;
    else if (digits(j)) return -1;
    if (*j->p == '.') {
        ++j->p;
        if (digits(j)) return -1;
    }
    if (*j->p == 'E' || *j->p == 'e') {
        ++j->p;
        if (*j->p == '+' || *j->p == '-') ++j->p;
        return digits(j);
    }
    return 0;
}

/* Invalid types/overflow become -1, never a valid zero action. Value errors
 * are terminal device rejections, not malformed Alink envelopes. */
static int integer(span_t s)
{
    const char *p = s.begin;
    int negative = *p == '-';
    uint32_t limit = (uint32_t)INT32_MAX + (unsigned)negative;
    uint32_t n = 0;
    for (p += negative; p < s.end; ++p) {
        unsigned d = (unsigned)(*p - '0');
        if (d > 9 || n > (limit - d) / 10u) return -1;
        n = 10u * n + d;
    }
    if (n > INT32_MAX) return INT32_MIN;
    return negative ? -(int)n : (int)n;
}

static int parameter(cmd_meta_t *c, span_t k, span_t v)
{
    if (equal(k, "cmd_id") || equal(k, "cmd_track_id")) {
        ptrdiff_t len = v.end - v.begin - 2;
        int track = equal(k, "cmd_track_id");
        char *dst = track ? c->track_id : c->cmd_id;
        if (*v.begin == '"' && len >= 1 && len <= CMD_ID_MAX_LEN) {
            memcpy(dst, v.begin + 1, (size_t)len);
            dst[len] = 0;
        }
        if (!track) return cmd_meta_valid_id(dst) ? 0 : -1;
        c->has_track_id = 1;
        if (!cmd_meta_valid_track_id(dst) || !strcmp(dst, ".") || !strcmp(dst, "..")) {
            /* Reserved invalid track: PLAY/NEXT => no_track, otherwise invalid_value. */
            memcpy(dst, ".", 2);
        }
        return 0;
    }
    if (equal(k, "temp_min") || equal(k, "temp_max") || equal(k, "tilt_max")) {
        char *end;
        errno = 0;
        double d = strtod(v.begin, &end);
        if (errno == ERANGE || end != v.end || !isfinite(d)) d = 1e9;
        if (equal(k, "temp_min")) {
            c->has_temp_min = 1;
            c->temp_min = d;
        } else if (equal(k, "temp_max")) {
            c->has_temp_max = 1;
            c->temp_max = d;
        } else {
            c->has_tilt_max = 1;
            c->tilt_max = d;
        }
        return 0;
    }
    int n = integer(v);
    if (equal(k, "cmd_ttl_ms")) {
        c->ttl_ms = n < 0 ? UINT32_MAX : (uint32_t)n;
    } else if (equal(k, "state_version")) {
        c->state_version = n;
    } else if (equal(k, "cmd_lock_state")) {
        c->has_lock = 1;
        c->lock_value = n;
    } else if (equal(k, "cmd_buzzer")) {
        c->has_buzzer = 1;
        c->buzzer = n;
    } else if (equal(k, "cmd_led")) {
        c->has_led = 1;
        c->led = n;
    } else if (equal(k, "cmd_fan")) {
        c->has_fan = 1;
        c->fan = n;
    } else if (equal(k, "manual_timeout_ms")) {
        c->has_manual_timeout = 1;
        c->manual_timeout_ms = n;
    } else if (equal(k, "cmd_music")) {
        c->has_music = 1;
        c->music = n;
    } else if (equal(k, "cmd_volume")) {
        c->has_volume = 1;
        c->volume = n;
    } /* Unknown keys are ignored. */
    return 0;
}

enum scope { ENVELOPE, PARAMETERS, SKIP };

static int value(parser_t *j, int depth, enum scope scope);

static int key_name(parser_t *j, int depth, int index, span_t *k)
{
    if (index >= JSON_KEYS) return -1;
    k->begin = j->p + 1;
    if (string_value(j)) return -1;
    k->end = j->p - 1;
    size_t n = (size_t)(k->end - k->begin);
    /* Alink keys are literal. Do not allow an escaped alias of a known key. */
    if (memchr(k->begin, '\\', n)) return -1;
    for (int i = 0; i < index; ++i) {
        span_t seen = j->keys[depth][i];
        if ((size_t)(seen.end - seen.begin) == n && !memcmp(k->begin, seen.begin, n)) return -1;
    }
    j->keys[depth][index] = *k;
    spaces(j);
    if (*j->p != ':') return -1;
    ++j->p;
    spaces(j);
    return 0;
}

static int container(parser_t *j, int depth, enum scope scope)
{
    int object = *j->p++ == '{';
    char close = object ? '}' : ']';
    int count = 0;
    spaces(j);
    if (*j->p != close) {
        for (;;) {
            span_t key = {0};
            if (object && key_name(j, depth, count++, &key)) return -1;
            int params = scope == ENVELOPE && equal(key, "params");
            span_t v = {j->p, NULL};
            if (value(j, depth + 1, params ? PARAMETERS : SKIP)) return -1;
            v.end = j->p;
            if (scope == PARAMETERS) {
                if (parameter(&j->cmd, key, v)) j->invalid = 1;
            } else if (scope == ENVELOPE) {
                if (params) j->params = 1;
                if (equal(key, "method") && !equal(v, "\"thing.service.property.set\""))
                    j->invalid = 1;
            }
            spaces(j);
            if (*j->p == close) break;
            if (*j->p != ',') return -1;
            ++j->p;
            spaces(j);
        }
    }
    ++j->p;
    return 0;
}

static int value(parser_t *j, int depth, enum scope scope)
{
    if (scope != SKIP && *j->p != '{') return -1;
    if (*j->p == '{' || *j->p == '[') {
        if (depth >= JSON_DEPTH) return -1;
        return container(j, depth, scope);
    }
    if (*j->p == '"') return string_value(j);
    if (!strncmp(j->p, "true", 4) || !strncmp(j->p, "null", 4)) j->p += 4;
    else if (!strncmp(j->p, "false", 5)) j->p += 5;
    else return number(j);
    return 0;
}

static int decode(const rx_t *r, cmd_meta_t *cmd, char id[ID_CAP])
{
    static parser_t j; /* Single MQTT task, never called by the receive callback. */
    size_t len = strlen(r->text);
    if (envelope_id(r->text, len, id) || r->reject) return -1;
    j.p = r->text;
    j.limit = r->text + len;
    j.params = j.invalid = 0;
    cmd_meta_reset(&j.cmd);
    j.cmd.recv_ms = r->received;
    spaces(&j);
    /* Extracting a reply address is never enough to execute the command. */
    if (value(&j, 0, ENVELOPE) || j.invalid || !j.params) return -1;
    spaces(&j);
    if (*j.p || !cmd_meta_valid_cloud_action(&j.cmd)) return -1;
    *cmd = j.cmd;
    return 0;
}

static int transport_ready(void)
{
    return LOAD(g_running) && !provision_service_active() && provision_service_connected();
}

static int allowed(void)
{
    return !app_monitor_mqtt_pause_requested() && transport_ready();
}

static void mqtt_disconnect_callback(void *args)
{
    (void)args;
    /* Never tear a session down on the vendor thread. */
    STORE(g_lost, 1);
}

int iot_mqtt_worker_alive(void)
{
    return LOAD(g_alive);
}

/* May be called by both the shell and the MQTT task. No payloads or credentials. */
static void mqtt_timeout(const char *stage)
{
    static uint32_t last;
    uint32_t now = app_monitor_now_ms();
    uint32_t previous = LOAD(last);
    if (previous && now - previous < 5000u) return;
    STORE(last, now ? now : 1u);
    printf("[mqtt] %s timed out; retaining resources\r\n", stage);
}

int iot_mqtt_is_connected(void)
{
    return LOAD(g_online) && !LOAD(g_lost) && LOAD(g_running);
}

int iot_mqtt_publish_now(void)
{
    STORE(g_publish_now, 1);
    return iot_mqtt_is_connected() ? 0 : -1;
}

static int publish(const char *topic, int n)
{
    MQTT_PUB_T *pub = &g_tx.publish;
    if (n <= 0 || (size_t)n >= sizeof(pub->data) ||
        (size_t)n + strlen(topic) + 7 > MQTT_CLI_SEND_BUF_SIZE ||
        copy_checked(pub->pub_topic, sizeof(pub->pub_topic), topic)) return -1;
    pub->len = n;
    pub->qos = QOS0;
    pub->retained = 0;
    if (!transport_ready() || !iot_mqtt_is_connected()) return -1;
    return MqttApiPublish(g_mqtt, pub) == MQTT_STATUS_SUCCESS ? 0 : -1;
}

static int publish_property_post(const app_post_t *post)
{
    MQTT_PUB_T *pub = &g_tx.publish;
    int n = app_monitor_format_post(pub->data, sizeof(pub->data), ++g_msg_id, post);
    if (app_monitor_mqtt_pause_requested() || publish(g_topic_post, n)) return -1;
    app_monitor_post_sent(post);
    return 0;
}

static int set_reply(const char *id, int code)
{
    MQTT_PUB_T *pub = &g_tx.publish;
    int n = snprintf(pub->data, sizeof(pub->data), "{\"id\":%s,\"code\":%d,\"data\":{}}", id, code);
    return publish(g_topic_set_reply, n);
}

static int dispatch_epoch(uint32_t epoch, int draining)
{
    static uint32_t last_log;
    uint32_t now = app_monitor_now_ms();
    if (LOAD(g_dropped) && now - last_log >= 5000u) {
        unsigned dropped = __atomic_exchange_n(&g_dropped, 0, __ATOMIC_ACQ_REL);
        last_log = now;
        printf("[mqtt] invalid/full RX, dropped %u frame(s)\n", dropped);
    }
    /* Drain a snapshot (at most REJ_SLOTS) before one regular command.
     * Do not let a continuously busy producer starve posts or commands. */
    unsigned stop = LOAD(g_rej_in);
    for (unsigned i = LOAD(g_rej_out); i != stop; ++i) {
        const reject_t *rej = &g_reject[i % REJ_SLOTS];
        int stale = rej->epoch != epoch;
        if (stale) dropped(1);
        int failed = !stale && set_reply(rej->id, 400);
        STORE(g_rej_out, i + 1);
        if (failed) return -1;
    }
    unsigned out = LOAD(g_out);
    if (out == LOAD(g_in)) return 0;
    rx_t *r = &g_rx[out % RX_SLOTS];
    char id[ID_CAP] = {0};
    cmd_meta_t cmd;
    int stale = r->epoch != epoch;
    int ok = !stale && decode(r, &cmd, id) == 0;
    STORE(g_out, out + 1);
    if (stale || !id[0]) {
        dropped(1);
        return 0;
    }
    if (!transport_ready() || !iot_mqtt_is_connected()) {
        dropped(1);
        return -1;
    }
    /* A pause stops submissions, not the reply for an already received set. */
    int code = ok && !draining && !app_monitor_submit_cmd(&cmd) ? 200 : 400;
    return set_reply(id, code);
}

static int dispatch(void)
{
    return dispatch_epoch(LOAD(g_epoch), 0);
}

static void sleep_ms(unsigned ms)
{
    osDelay((ms * osKernelGetTickFreq() + 999u) / 1000u);
}

static int mqtt_connect_once(void)
{
    static uint32_t sequence;
    MQTT_CONNE_T *conn = &g_tx.connect;
    /* Paho MQTTClient.c:441 仅保存 topicFilter 指针而不拷贝字符串，必须使用 static 生命周期 */
    static MQTT_SUB_T sub;
    int ret;
    if (g_mqtt) return -1;

    if (aliyun_build_mqtt_auth(ALIYUN_PRODUCT_KEY, ALIYUN_DEVICE_NAME, ALIYUN_DEVICE_SECRET,
                               ALIYUN_AUTH_DEFAULT_TIMESTAMP, ALIYUN_REGION_ID,
                               g_client_id, sizeof(g_client_id),
                               g_username, sizeof(g_username),
                               g_password, sizeof(g_password),
                               g_mqtt_host, sizeof(g_mqtt_host)) != 0) {
        HDF_LOGE("%s build aliyun auth failed (triples empty?)", MQTT_TAG);
        return -1;
    }

    g_mqtt = MqttApiInit();
    if (!g_mqtt) {
        HDF_LOGE("%s MqttApiInit failed", MQTT_TAG);
        return -1;
    }
    g_phase = HANDLE_RELEASE; /* No SDK loop until Connect succeeds. */

    memset(conn, 0, sizeof(*conn));
    if (copy_checked(conn->addr, sizeof(conn->addr), g_mqtt_host) ||
        copy_checked(conn->clinetId, sizeof(conn->clinetId), g_client_id) ||
        copy_checked(conn->userName, sizeof(conn->userName), g_username) ||
        copy_checked(conn->passwd, sizeof(conn->passwd), g_password)) return -1;
    conn->port = APP_ALIYUN_PORT;
    conn->disconnect_cb = mqtt_disconnect_callback;
    if (!allowed()) return -1;
    STORE(g_lost, 0);
    ret = MqttApiConnect(g_mqtt, conn, APP_MQTT_CONNECT_TIMEOUT_MS);
    memset(conn, 0, sizeof(*conn));
    if (ret != MQTT_STATUS_SUCCESS) return -1;
    /* Connect returns before LoopThread sets online. Do not free its handle
     * or start another session while that worker is still starting. */
    g_phase = HANDLE_STARTING;
    uint32_t started = app_monitor_now_ms();
    while (!LOAD(g_lost) && MqttApiIsonline(g_mqtt) != MQTT_STATUS_IS_ONLINE) {
        if (!allowed()) return -1;
        if (app_monitor_now_ms() - started >= MQTT_ONLINE_WAIT_MS) {
            mqtt_timeout("startup");
            return -1;
        }
        osDelay(1);
    }
    g_phase = HANDLE_ACTIVE;
    if (!allowed() || LOAD(g_lost)) return -1;
    memset(&sub, 0, sizeof(sub));
    if (copy_checked(sub.sub_topic, sizeof(sub.sub_topic), g_topic_set)) return -1;
    sub.qos = QOS0;
    sub.cb = property_set_callback;
    if (!++sequence) ++sequence;
    STORE(g_epoch, sequence);
    if (MqttApiSubscribe(g_mqtt, &sub) != MQTT_STATUS_SUCCESS || !allowed() || LOAD(g_lost)) return -1;
    STORE(g_online, 1);
    return 0;
}

/* Only the MQTT task advances the SDK handle. A timeout preserves the phase
 * so the next attempt cannot double-disconnect or race a late LoopThread. */
static int mqtt_release_step(void)
{
    if (g_phase == HANDLE_STARTING) {
        if (!LOAD(g_lost) && MqttApiIsonline(g_mqtt) != MQTT_STATUS_IS_ONLINE) return -1;
        g_phase = HANDLE_ACTIVE;
    }
    if (g_phase == HANDLE_ACTIVE) {
        g_phase = MqttApiIsonline(g_mqtt) == MQTT_STATUS_IS_ONLINE ? HANDLE_STOPPING : HANDLE_RELEASE;
    }
    if (g_phase == HANDLE_STOPPING) {
        if (MqttApiDisconnect(g_mqtt) != MQTT_STATUS_SUCCESS) return -1;
        g_phase = HANDLE_RELEASE;
    }
    return MqttApiDeinit(g_mqtt) == MQTT_STATUS_SUCCESS ? 0 : -1;
}

static int mqtt_cleanup(void)
{
    /* On a requested pause, stop intake first. The current worker still
     * owns STA until mqtt_end; reject its bounded backlog before release. */
    uint32_t started = app_monitor_now_ms();
    while (__atomic_exchange_n(&g_rx_gate, 1, __ATOMIC_ACQ_REL)) {
        if (app_monitor_now_ms() - started >= MQTT_CLEANUP_WAIT_MS) {
            mqtt_timeout("RX close");
            return -1;
        }
        osDelay(1);
    }
    uint32_t closing = __atomic_exchange_n(&g_epoch, 0, __ATOMIC_ACQ_REL);
    STORE(g_rx_gate, 0);
    if (closing && iot_mqtt_is_connected() && app_monitor_mqtt_pause_requested()) {
        for (unsigned i = 0; i < RX_SLOTS; ++i) {
            if (dispatch_epoch(closing, 1) || LOAD(g_out) == LOAD(g_in)) break;
        }
    }
    STORE(g_online, 0);
    while (g_mqtt) {
        if (app_monitor_now_ms() - started >= MQTT_CLEANUP_WAIT_MS) {
            mqtt_timeout("cleanup");
            return -1; /* Keep both handle and monitor ownership. */
        }
        if (!mqtt_release_step()) g_mqtt = NULL;
        else sleep_ms(APP_MQTT_TASK_TICK_MS);
    }
    /* No old producer can commit past the epoch exchange. Account for
     * undrainable entries on stop, connection loss or a failed reply. */
    unsigned in = LOAD(g_in), rej = LOAD(g_rej_in);
    unsigned pending = (in - LOAD(g_out)) + (rej - LOAD(g_rej_out));
    if (pending) dropped(pending);
    STORE(g_out, in);
    STORE(g_rej_out, rej);
    app_monitor_mqtt_end();
    return 0;
}

static int wifi_connect_forever(void)
{
    while (LOAD(g_running)) {
        if (!app_monitor_mqtt_pause_requested() && !provision_service_active()) {
            if (provision_service_connected()) return 0;
            (void)provision_service_boot_connect(app_monitor_now_ms());
            if (!provision_service_wait_connected(APP_MQTT_TASK_TICK_MS) && allowed()) return 0;
        }
        /* With no config wait_connected returns immediately. */
        sleep_ms(APP_MQTT_TASK_TICK_MS);
    }
    return -1;
}

static void online_loop(void)
{
    app_post_t post = {0};
    app_monitor_peek_state(&post, 1);
    if (publish_property_post(&post)) return; /* Always resync current state first. */
    uint32_t last = app_monitor_now_ms();
    while (allowed() && iot_mqtt_is_connected()) {
        if (dispatch()) break;
        int event = app_monitor_peek_post(&post);
        int force = __atomic_exchange_n(&g_publish_now, 0, __ATOMIC_ACQ_REL);
        if (event || force || post.changed ||
            app_monitor_now_ms() - last >= APP_REPORT_PERIOD_MS) {
            if (publish_property_post(&post)) break;
            last = app_monitor_now_ms();
        }
        sleep_ms(APP_MQTT_TASK_TICK_MS);
    }
}

static void mqtt_task(void *arg)
{
    (void)arg;
    if (!build_topics()) {
        while (LOAD(g_running)) {
            if (wifi_connect_forever()) break;
            if (!app_monitor_mqtt_begin()) continue;
            if (allowed() && !mqtt_connect_once()) online_loop();
            /* Every successful begin owns a mandatory teardown, even after
             * stop. Never reconnect or clear alive while the handle is held. */
            while (mqtt_cleanup()) sleep_ms(APP_MQTT_TASK_TICK_MS);
            for (unsigned wait = 0; wait < APP_MQTT_RECONNECT_INTERVAL_MS && allowed();
                 wait += APP_MQTT_TASK_TICK_MS) sleep_ms(APP_MQTT_TASK_TICK_MS);
        }
    }
    STORE(g_running, 0);
    STORE(g_alive, 0); /* No more calls into provisioning, monitor or SDK after this point. */
}

int iot_mqtt_start(void)
{
    const osThreadAttr_t attr = {
        .name = "coldchain_mqtt", .stack_size = MQTT_TASK_STACK, .priority = osPriorityNormal
    };
    int idle = 0;
    if (!__atomic_compare_exchange_n(&g_alive, &idle, 1, 0, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        return LOAD(g_running) ? 0 : -2; /* Teardown pending: caller may retry later. */
    }
    STORE(g_running, 1);
    if (!osThreadNew(mqtt_task, NULL, &attr)) {
        STORE(g_running, 0);
        STORE(g_alive, 0);
        return -1;
    }
    return 0;
}

void iot_mqtt_stop(void)
{
    STORE(g_running, 0);
    uint32_t started = app_monitor_now_ms();
    while (LOAD(g_alive)) {
        if (app_monitor_now_ms() - started >= MQTT_EXIT_WAIT_MS) {
            mqtt_timeout("exit");
            return;
        }
        osDelay(1);
    }
}
