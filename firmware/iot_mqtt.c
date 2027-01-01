/*
 * iot_mqtt.c — 阿里云 IoT MQTT 接入实现（基于厂商 pahomqtt 封装 mqtt_api.h + ESP-12F Wi-Fi）
 *
 * 依赖的厂商组件（均在 device/board/newland/nlef407/liteos_m 下）：
 *   - drivers/pahomqtt      : MqttApiInit/Connect/Subscribe/Publish/Disconnect（lwIP TCP）
 *   - drivers/lwip_adapter  : WifiStaConnect(ssid,pwd,timeout) / lwIP 网络栈
 *   - drivers/wifi          : ESP-12F 驱动（USART3）
 *   - service/S01_Net_service/wifi_sta_service.c 已由系统自动创建 WIFI_STA 线程
 *
 * 注意：厂商 drivers/pahomqtt/mqtt_api.h 中 MQTT_PUB_TOPIC_SIZE / MQTT_SUB_TOPIC_SIZE 为 64 字节，
 * 若 productKey+deviceName 较长导致主题超过 63 字节，请把这两个宏调到 128 后重新 hb build（见 README）。
 */
#include "iot_mqtt.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* 三元组与现场 Wi-Fi（均在 .gitignore 的 device_triples.h 中覆盖；必须在 app_config.h 之前包含） */
#if defined(__has_include)
#if __has_include("device_triples.h")
#include "device_triples.h"
#define TRIPLES_FROM_REAL_FILE 1
#else
#include "device_triples.example.h"
#define TRIPLES_FROM_REAL_FILE 0
#endif
#else
#include "device_triples.h"
#define TRIPLES_FROM_REAL_FILE 1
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

#define LOG_TAG "[coldchain/mqtt]"

/* 厂商 wifi_sta_app.h 中 WifiStaDisconnect 原型拼写错误(voids)，包含该头文件会编译失败，
 * 这里按厂商实现(wifi_sta_app.c)只声明需要的函数 */
extern int WifiStaConnect(char *ssid, char *pwd, uint16_t timeOutMs);

/* 主题缓冲区（独立于 MQTT_PUB_TOPIC_SIZE，便于前置长度校验） */
#define TOPIC_BUF_SIZE   192
#define PAYLOAD_BUF_SIZE 512
#define MQTT_TASK_STACK  APP_MQTT_PUB_TASK_STACK

/* 阿里云物模型主题相对后缀 */
#define ALINK_TOPIC_PROP_POST     "thing/event/property/post"
#define ALINK_TOPIC_PROP_SET      "thing/service/property/set"
#define ALINK_TOPIC_PROP_SET_REPLY "thing/service/property/set_reply"

static MQTT_CLI_Handle *g_mqtt = NULL;
static volatile int g_connected = 0;
static volatile int g_task_running = 0;
static volatile int g_publish_now = 0;
static osThreadId_t g_task_id = NULL;

static char g_topic_post[TOPIC_BUF_SIZE];
static char g_topic_set[TOPIC_BUF_SIZE];
static char g_topic_set_reply[TOPIC_BUF_SIZE];
static char g_client_id[160];
static char g_username[160];
static char g_password[96];
static char g_mqtt_host[128];

static int g_msg_id = 0;

/* ========================================================================= */
/* 工具函数                                                                   */
/* ========================================================================= */
/* 保证 JSON 数值合法：非有限值/负零统一成 0.0 */
static double json_num(double v)
{
    if (!isfinite(v)) {
        return 0.0;
    }
    if (v == 0.0) {
        return 0.0; /* 消除 -0.00 */
    }
    return v;
}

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
        HDF_LOGE("%s topic post too long (%d >= %d)", LOG_TAG, n, MQTT_PUB_TOPIC_SIZE);
        return -1;
    }
    n = snprintf(g_topic_set, sizeof(g_topic_set), "/sys/%s/%s/%s",
                 ALIYUN_PRODUCT_KEY, ALIYUN_DEVICE_NAME, ALINK_TOPIC_PROP_SET);
    if (n <= 0 || (size_t)n >= sizeof(g_topic_set) || n >= MQTT_SUB_TOPIC_SIZE) {
        HDF_LOGE("%s topic set too long (%d >= %d)", LOG_TAG, n, MQTT_SUB_TOPIC_SIZE);
        return -1;
    }
    n = snprintf(g_topic_set_reply, sizeof(g_topic_set_reply), "/sys/%s/%s/%s",
                 ALIYUN_PRODUCT_KEY, ALIYUN_DEVICE_NAME, ALINK_TOPIC_PROP_SET_REPLY);
    /* set_reply 为可选回复：主题超长时仅关闭回复，不影响上报与订阅 */
    if (n <= 0 || (size_t)n >= sizeof(g_topic_set_reply) || n >= MQTT_PUB_TOPIC_SIZE) {
        HDF_LOGW("%s topic set_reply too long (%d >= %d), reply disabled", LOG_TAG, n, MQTT_PUB_TOPIC_SIZE);
        g_topic_set_reply[0] = '\0';
    }
    return 0;
}

/* 轻量 JSON 取值：在 json 中查找 "key" 后的值（字符串或数字/整数），
 * 只用于解析阿里云 property/set 固定结构，避免引入 cJSON 体积 */
static int json_get_token(const char *json, const char *key, char *out, size_t out_size)
{
    char pattern[48];
    const char *p;
    const char *end;
    size_t len;

    if (json == NULL || key == NULL || out == NULL || out_size == 0) {
        return 0;
    }
    snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    p = strstr(json, pattern);
    if (p == NULL) {
        return 0;
    }
    p += strlen(pattern);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
        p++;
    }
    if (*p != ':') {
        return 0;
    }
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') {
        p++;
    }

    if (*p == '"') {
        p++;
        end = strchr(p, '"');
        if (end == NULL) {
            return 0;
        }
        len = (size_t)(end - p);
    } else {
        end = p;
        while (*end != '\0' && *end != ',' && *end != '}' && *end != ' ' && *end != '\r' && *end != '\n') {
            end++;
        }
        len = (size_t)(end - p);
    }
    if (len == 0 || len >= out_size) {
        return 0;
    }
    memcpy(out, p, len);
    out[len] = '\0';
    return 1;
}

/* 从 property/set 的 params 中提取阈值/命令并下发到状态机；返回 0=全部有效，-1=存在非法/被拒参数 */
static int handle_property_set(const char *payload)
{
    char tok[48];
    double v;
    int rejected = 0;

    if (json_get_token(payload, "cmd_lock_state", tok, sizeof(tok))) {
        int cmd = atoi(tok);
        if (app_monitor_cmd_lock(cmd) == 0) {
            printf("%s cloud cmd_lock_state=%d accepted\r\n", LOG_TAG, cmd);
        } else {
            rejected = 1;
            printf("%s cloud cmd_lock_state=%d invalid\r\n", LOG_TAG, cmd);
        }
    }
    if (json_get_token(payload, "cmd_buzzer", tok, sizeof(tok))) {
        int cmd = atoi(tok);
        if (app_monitor_cmd_buzzer(cmd) == 0) {
            printf("%s cloud cmd_buzzer=%d accepted\r\n", LOG_TAG, cmd);
        } else {
            rejected = 1;
            printf("%s cloud cmd_buzzer=%d invalid\r\n", LOG_TAG, cmd);
        }
    }
    if (json_get_token(payload, "temp_max", tok, sizeof(tok))) {
        v = strtod(tok, NULL);
        if (app_monitor_set_temp_max(v) == 0) {
            printf("%s cloud temp_max=%.2f accepted\r\n", LOG_TAG, v);
        } else {
            rejected = 1;
            printf("%s cloud temp_max=%.2f rejected\r\n", LOG_TAG, v);
        }
    }
    if (json_get_token(payload, "temp_min", tok, sizeof(tok))) {
        v = strtod(tok, NULL);
        if (app_monitor_set_temp_min(v) == 0) {
            printf("%s cloud temp_min=%.2f accepted\r\n", LOG_TAG, v);
        } else {
            rejected = 1;
            printf("%s cloud temp_min=%.2f rejected\r\n", LOG_TAG, v);
        }
    }
    if (json_get_token(payload, "tilt_max", tok, sizeof(tok))) {
        v = strtod(tok, NULL);
        if (app_monitor_set_tilt_max(v) == 0) {
            printf("%s cloud tilt_max=%.2f accepted\r\n", LOG_TAG, v);
        } else {
            rejected = 1;
            printf("%s cloud tilt_max=%.2f rejected\r\n", LOG_TAG, v);
        }
    }
    return rejected ? -1 : 0;
}

/* 订阅回调：在 paho 接收线程中执行，只做解析 + 投递命令（app_monitor 接口线程安全） */
static void property_set_callback(MessageData *md)
{
    MQTTMessage *message;
    char payload[PAYLOAD_BUF_SIZE];
    char id[48];
    int len;
    int code;

    if (md == NULL || md->message == NULL) {
        return;
    }
    message = md->message;
    len = (int)message->payloadlen;
    if (len <= 0 || message->payload == NULL) {
        return;
    }
    if (len > (int)sizeof(payload) - 1) {
        len = (int)sizeof(payload) - 1;
    }
    memcpy(payload, message->payload, (size_t)len);
    payload[len] = '\0';
    printf("%s property/set[%d]: %s\r\n", LOG_TAG, len, payload);

    /* 提取阿里云消息 id，用于可选的 set_reply 回包 */
    id[0] = '\0';
    (void)json_get_token(payload, "id", id, sizeof(id));

    code = (handle_property_set(payload) == 0) ? 200 : 400;

    /* 可选：回复 set_reply {"id":"...","code":200|400,"data":{}} */
    if (g_mqtt != NULL && g_connected && g_topic_set_reply[0] != '\0') {
        MQTT_PUB_T pub;
        char reply[128];
        int n = snprintf(reply, sizeof(reply), "{\"id\":\"%s\",\"code\":%d,\"data\":{}}", id, code);
        if (n > 0 && (size_t)n < sizeof(reply)) {
            memset(&pub, 0, sizeof(pub));
            if (copy_checked(pub.pub_topic, sizeof(pub.pub_topic), g_topic_set_reply) != 0) {
                HDF_LOGE("%s set_reply topic overflow (max %u)", LOG_TAG, (unsigned)(sizeof(pub.pub_topic) - 1));
                return;
            }
            snprintf(pub.data, sizeof(pub.data), "%s", reply);
            pub.len = n;
            pub.qos = QOS0;
            pub.retained = 0;
            (void)MqttApiPublish(g_mqtt, &pub);
        }
    }
}

static void mqtt_disconnect_callback(void *args)
{
    (void)args;
    g_connected = 0;
    HDF_LOGW("%s MQTT disconnected", LOG_TAG);
}

/* ========================================================================= */
/* 连接 / 订阅 / 发布                                                         */
/* ========================================================================= */
static int mqtt_connect_once(void)
{
    MQTT_CONNE_T conn;
    /* Paho MQTTClient.c:441 仅保存 topicFilter 指针而不拷贝字符串，必须使用 static 生命周期 */
    static MQTT_SUB_T sub;
    int ret;

    if (aliyun_build_mqtt_auth(ALIYUN_PRODUCT_KEY, ALIYUN_DEVICE_NAME, ALIYUN_DEVICE_SECRET,
                               ALIYUN_AUTH_DEFAULT_TIMESTAMP, ALIYUN_REGION_ID,
                               g_client_id, sizeof(g_client_id),
                               g_username, sizeof(g_username),
                               g_password, sizeof(g_password),
                               g_mqtt_host, sizeof(g_mqtt_host)) != 0) {
        HDF_LOGE("%s build aliyun auth failed (triples empty?)", LOG_TAG);
        return -1;
    }

    if (g_mqtt == NULL) {
        g_mqtt = MqttApiInit();
        if (g_mqtt == NULL) {
            HDF_LOGE("%s MqttApiInit failed", LOG_TAG);
            return -1;
        }
    }

    memset(&conn, 0, sizeof(conn));
    if (copy_checked(conn.addr, sizeof(conn.addr), g_mqtt_host) != 0) {
        HDF_LOGE("%s mqtt host too long (max %u)", LOG_TAG, (unsigned)(sizeof(conn.addr) - 1));
        return -1;
    }
    conn.port = APP_ALIYUN_PORT;
    snprintf(conn.clinetId, sizeof(conn.clinetId), "%s", g_client_id);
    snprintf(conn.userName, sizeof(conn.userName), "%s", g_username);
    snprintf(conn.passwd, sizeof(conn.passwd), "%s", g_password);
    conn.willFlag = 0;
    conn.disconnect_cb = mqtt_disconnect_callback;

    printf("%s connecting %s:%d ...\n", LOG_TAG, conn.addr, conn.port);
    ret = MqttApiConnect(g_mqtt, &conn, APP_MQTT_CONNECT_TIMEOUT_MS);
    if (ret != MQTT_STATUS_SUCCESS) {
        HDF_LOGE("%s MqttApiConnect failed ret=%d", LOG_TAG, ret);
        (void)MqttApiDisconnect(g_mqtt);
        return -1;
    }

    memset(&sub, 0, sizeof(sub));
    if (copy_checked(sub.sub_topic, sizeof(sub.sub_topic), g_topic_set) != 0) {
        HDF_LOGE("%s sub topic too long (max %u)", LOG_TAG, (unsigned)(sizeof(sub.sub_topic) - 1));
        (void)MqttApiDisconnect(g_mqtt);
        return -1;
    }
    sub.qos = QOS0;
    sub.cb = property_set_callback;
    ret = MqttApiSubscribe(g_mqtt, &sub);
    if (ret != MQTT_STATUS_SUCCESS) {
        HDF_LOGE("%s MqttApiSubscribe failed ret=%d", LOG_TAG, ret);
        (void)MqttApiDisconnect(g_mqtt);
        return -1;
    }

    g_connected = 1;
    printf("%s mqtt connected, subscribed %s\n", LOG_TAG, g_topic_set);
    return 0;
}

static void mqtt_cleanup(void)
{
    if (g_mqtt != NULL) {
        if (g_connected) {
            (void)MqttApiDisconnect(g_mqtt);
        }
        g_connected = 0;
    }
}

int iot_mqtt_publish_now(void)
{
    g_publish_now = 1;
    return g_connected ? 0 : -1;
}

/* 组包并发布 thing.event.property.post */
static int publish_property_post(void)
{
    MQTT_PUB_T pub;
    app_telemetry_t t;
    char payload[PAYLOAD_BUF_SIZE];
    int n;

    if (!g_connected || g_mqtt == NULL) {
        return -1;
    }
    app_monitor_get_telemetry(&t);
    g_msg_id++;
    if (g_msg_id <= 0) {
        g_msg_id = 1;
    }

    /* 字段严格按 docs/API_CONTRACT.md 的 8 个上报属性，逐字一致 */
    n = snprintf(payload, sizeof(payload),
                 "{\"id\":\"%d\",\"version\":\"%s\",\"params\":{"
                 "\"temp_raw\":%.2f,\"temp_filtered\":%.2f,\"humidity\":%.2f,"
                 "\"tilt_angle\":%.2f,\"accel_g\":%.2f,"
                 "\"lock_state\":%d,\"alarm_type\":%d,\"buzzer_on\":%d"
                 "},\"method\":\"%s\"}",
                 g_msg_id, APP_ALIYUN_MQTT_VERSION,
                 json_num(t.temp_raw), json_num(t.temp_filtered), json_num(t.humidity),
                 json_num(t.tilt_angle), json_num(t.accel_g),
                 t.lock_state, t.alarm_type, t.buzzer_on,
                 "thing.event.property.post");
    if (n <= 0 || (size_t)n >= sizeof(payload)) {
        HDF_LOGE("%s property post payload overflow", LOG_TAG);
        return -2;
    }

    memset(&pub, 0, sizeof(pub));
    if (copy_checked(pub.pub_topic, sizeof(pub.pub_topic), g_topic_post) != 0) {
        HDF_LOGE("%s pub topic too long (max %u)", LOG_TAG, (unsigned)(sizeof(pub.pub_topic) - 1));
        return -2;
    }
    snprintf(pub.data, sizeof(pub.data), "%s", payload);
    pub.len = n;
    pub.qos = QOS0;
    pub.retained = 0;

    if (MqttApiPublish(g_mqtt, &pub) != MQTT_STATUS_SUCCESS) {
        HDF_LOGW("%s MqttApiPublish failed", LOG_TAG);
        return -3;
    }
    printf("%s pub[%d] %s\n", LOG_TAG, n, payload);
    return 0;
}

/* ========================================================================= */
/* MQTT 后台任务                                                              */
/* ========================================================================= */
static int wifi_connect_forever(void)
{
    while (g_task_running) {
        printf("%s wifi connecting ssid=%s ...\n", LOG_TAG, APP_WIFI_SSID);
        if (WifiStaConnect((char *)APP_WIFI_SSID, (char *)APP_WIFI_PASSWORD,
                           APP_WIFI_CONNECT_TIMEOUT_MS) == 0) {
            printf("%s wifi connected\n", LOG_TAG);
            return 0;
        }
        HDF_LOGW("%s wifi connect failed, retry...", LOG_TAG);
        osDelay(2000);
    }
    return -1;
}

static void mqtt_task(void *arg)
{
    int elapsed_ms = 0;
    int report_ms = 0;
    (void)arg;

    if (build_topics() != 0) {
        HDF_LOGE("%s build topics failed, task exit", LOG_TAG);
        g_task_running = 0;
        return;
    }
#if !TRIPLES_FROM_REAL_FILE
    printf("%s [warn] device_triples.h not found, using placeholder example triples\n", LOG_TAG);
#endif

    if (wifi_connect_forever() != 0) {
        return;
    }

    while (g_task_running) {
        if (!g_connected) {
            if (mqtt_connect_once() != 0) {
                /* 重连退避：分片延时，便于 stop 及时退出 */
                int wait_ms = 0;
                while (wait_ms < APP_MQTT_RECONNECT_INTERVAL_MS && g_task_running) {
                    osDelay(APP_MQTT_TASK_TICK_MS);
                    wait_ms += APP_MQTT_TASK_TICK_MS;
                }
                continue;
            }
            /* 连接成功后立即上报一次当前状态 */
            (void)publish_property_post();
            report_ms = 0;
            elapsed_ms = 0;
        }

        /* 状态变化立即上报；否则每 2s 周期上报 */
        if (app_monitor_consume_report_flag() || g_publish_now) {
            g_publish_now = 0;
            if (publish_property_post() != 0) {
                mqtt_cleanup();
            } else {
                report_ms = 0;
            }
        } else if (report_ms + APP_MQTT_TASK_TICK_MS >= APP_REPORT_PERIOD_MS) {
            if (publish_property_post() != 0) {
                mqtt_cleanup();
            }
            report_ms = 0;
        }

        osDelay(APP_MQTT_TASK_TICK_MS);
        elapsed_ms += APP_MQTT_TASK_TICK_MS;
        report_ms += APP_MQTT_TASK_TICK_MS;
        if (elapsed_ms > 3600000) {
            elapsed_ms = 0; /* 防溢出 */
        }
    }
    mqtt_cleanup();
}

int iot_mqtt_start(void)
{
    osThreadAttr_t attr;

    if (g_task_running) {
        return 0;
    }
    memset(&attr, 0, sizeof(attr));
    attr.name = "coldchain_mqtt";
    attr.stack_size = MQTT_TASK_STACK;
    attr.priority = osPriorityNormal;

    g_task_running = 1;
    g_task_id = osThreadNew(mqtt_task, NULL, &attr);
    if (g_task_id == NULL) {
        g_task_running = 0;
        HDF_LOGE("%s osThreadNew(mqtt) failed", LOG_TAG);
        return -1;
    }
    HDF_LOGI("%s mqtt task created", LOG_TAG);
    return 0;
}

void iot_mqtt_stop(void)
{
    g_task_running = 0;
    g_connected = 0;
}

int iot_mqtt_is_connected(void)
{
    return g_connected ? 1 : 0;
}