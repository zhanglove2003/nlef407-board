/*
 * aliyun_auth.h — 阿里云 IoT 三元组动态鉴权（HMAC-SHA256），纯 C 无外部依赖
 *
 * 参考阿里云 IoT 官方文档《MQTT-TCP 连接域名与鉴权参数》：
 *   clientId  = "{deviceName}|securemode=3,signmethod=hmacsha256,timestamp={ts}|"
 *   username  = "{deviceName}&{productKey}"
 *   password  = hex_lower(HMAC_SHA256(deviceSecret,
 *               "clientId{deviceName}deviceName{deviceName}productKey{productKey}timestamp{ts}"))
 *   mqttHost  = "{productKey}.iot-as-mqtt.{regionId}.aliyuncs.com"
 * securemode=3 表示 TCP 直连（非 TLS，端口 1883）；如改用 TLS 端口 8883 需改为 securemode=2
 * 并使用 mbedtls 网络层（当前板卡样例 pahomqtt 为明文 TCP，故取 3）。
 */
#ifndef ALIYUN_AUTH_H
#define ALIYUN_AUTH_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 设备无 RTC，使用阿里云允许的固定时间戳（2010-01-01 00:00:00 UTC 的毫秒值） */
#define ALIYUN_AUTH_DEFAULT_TIMESTAMP "2524608000000"

/* SHA-256：输出 32 字节摘要 */
void algo_sha256(const uint8_t *data, size_t len, uint8_t out[32]);

/* HMAC-SHA256：输出 32 字节摘要 */
void algo_hmac_sha256(const uint8_t *key, size_t key_len,
                      const uint8_t *msg, size_t msg_len,
                      uint8_t out[32]);

/* SHA-256 / HMAC-SHA256 的小写十六进制输出（out_hex 至少 65 字节） */
void algo_sha256_hex(const uint8_t *data, size_t len, char out_hex[65]);
void algo_hmac_sha256_hex(const uint8_t *key, size_t key_len,
                          const uint8_t *msg, size_t msg_len,
                          char out_hex[65]);

/*
 * 生成阿里云 MQTT 连接参数。
 * 任一输入为空串或输出缓冲区不足时返回 -1，成功返回 0。
 * mqtt_host 允许传 NULL（不需要生成 host 时）。
 */
int aliyun_build_mqtt_auth(const char *product_key, const char *device_name,
                           const char *device_secret, const char *timestamp,
                           const char *region_id,
                           char *client_id, size_t client_id_size,
                           char *username, size_t username_size,
                           char *password, size_t password_size,
                           char *mqtt_host, size_t mqtt_host_size);

#ifdef __cplusplus
}
#endif

#endif /* ALIYUN_AUTH_H */