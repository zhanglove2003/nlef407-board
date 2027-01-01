/*
 * firmware/stubs/mqtt_api.h — 主机侧语法检查用最小 stub
 * 真实文件：device/board/newland/nlef407/liteos_m/drivers/pahomqtt/mqtt_api.h
 * 结构体字段（含 clinetId 拼写）、缓冲区大小 64 与返回码均按真实头文件核对。
 */
#ifndef MQTT_API_H
#define MQTT_API_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MQTT_API_VERSION       4
#define MQTT_CLI_SEND_BUF_SIZE (1 * 1024)
#define MQTT_CLI_RECV_BUF_SIZE (1 * 1024)
#define MQTT_PUB_TOPIC_SIZE    64
#define MQTT_SUB_TOPIC_SIZE    64
#define MQTT_WILL_TOPIC_SIZE   64

#define MQTT_STATUS_ALREADY_LINK          9
#define MQTT_STATUS_IS_ONLINE             1
#define MQTT_STATUS_SUCCESS               0
#define MQTT_STATUS_LINK_SERVER_FAILED   -1
#define MQTT_STATUS_LINK_MQTT_FAILED     -2
#define MQTT_STATUS_CREATE_THREAD_FAILED -3
#define MQTT_STATUS_PUB_FAILED           -4
#define MQTT_STATUS_SUB_FAILED           -5
#define MQTT_STATUS_UNSUB_FAILED         -6
#define MQTT_STATUS_UNLINK               -7
#define MQTT_STATUS_HANDLE_NULL          -8
#define MQTT_STATUS_DISCONN_FAILED       -9

enum QoS { QOS0, QOS1, QOS2 };

typedef struct MQTTMessage {
    enum QoS qos;
    uint8_t retained;
    uint8_t dup;
    uint16_t id;
    size_t payloadlen;
    void *payload;
} MQTTMessage;

typedef struct MessageData {
    MQTTMessage *message;
    char *topicName;
    int topicLen;
} MessageData;

typedef struct {
    void *network;
    void *client;
    uint8_t mqtt_send_buffer[MQTT_CLI_SEND_BUF_SIZE];
    uint8_t mqtt_recv_buffer[MQTT_CLI_RECV_BUF_SIZE];
    void *loop_tid;
    void (*disconnect_cb)(void *);
    int isOnline;
} MQTT_CLI_Handle;

typedef struct {
    char addr[64];
    int port;
    char clinetId[256];
    char userName[256];
    char passwd[256];
    unsigned char willFlag;
    char will_topic[MQTT_WILL_TOPIC_SIZE];
    char data[MQTT_CLI_SEND_BUF_SIZE];
    int len;
    void (*disconnect_cb)(void *);
} MQTT_CONNE_T;

typedef struct {
    char pub_topic[MQTT_PUB_TOPIC_SIZE];
    char data[MQTT_CLI_SEND_BUF_SIZE];
    int len;
    enum QoS qos;
    char retained;
} MQTT_PUB_T;

typedef struct {
    char sub_topic[MQTT_SUB_TOPIC_SIZE];
    enum QoS qos;
    void (*cb)(MessageData *);
} MQTT_SUB_T;

MQTT_CLI_Handle *MqttApiInit(void);
int MqttApiDeinit(MQTT_CLI_Handle *handle);
int MqttApiConnect(MQTT_CLI_Handle *handle, MQTT_CONNE_T *mqtt_conn, int timeOutMs);
int MqttApiDisconnect(MQTT_CLI_Handle *handle);
int MqttApiPublish(MQTT_CLI_Handle *handle, MQTT_PUB_T *mqtt_pub);
int MqttApiSubscribe(MQTT_CLI_Handle *handle, MQTT_SUB_T *mqtt_sub);
int MqttApiUnsubscribe(MQTT_CLI_Handle *handle, const char *sub_topic);
int MqttApiIsonline(MQTT_CLI_Handle *handle);

#ifdef __cplusplus
}
#endif

#endif /* MQTT_API_H */