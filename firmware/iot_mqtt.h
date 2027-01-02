/*
 * iot_mqtt.h — 阿里云 IoT 平台 MQTT 接入（Alink 物模型）
 *
 * 流程：
 *   1) Wi-Fi(ESP-12F) 连网 → 2) 依据三元组用 HMAC-SHA256 生成 clientId/username/password
 *   → 3) 连接 {pk}.iot-as-mqtt.{region}.aliyuncs.com:1883
 *   → 4) 订阅 /sys/{pk}/{dn}/thing/service/property/set 处理云端下发
 *   → 5) 每 2s 周期上报 thing.event.property.post；状态变化时立即上报
 *
 * 三元组头文件：firmware/device_triples.h（由 tools/gen_device_config.py 生成，不入库）；
 * 不存在时回退 include firmware/device_triples.example.h 的占位值（连不上云端，仅保证可编译）。
 */
#ifndef IOT_MQTT_H
#define IOT_MQTT_H

#ifdef __cplusplus
extern "C" {
#endif

/* 0: started/already running; -1: creation failed; -2: previous teardown pending. */
int iot_mqtt_start(void);
/* Remains true until all SDK and monitor cleanup has completed. */
int iot_mqtt_worker_alive(void);
/* 停止并释放（由 e_shell 案例 exitTask 调用） */
void iot_mqtt_stop(void);

/* 当前 MQTT 是否在线：1 在线 0 离线 */
int iot_mqtt_is_connected(void);

/* 立即上报一次属性（调试用，返回 0 成功） */
int iot_mqtt_publish_now(void);

#ifdef __cplusplus
}
#endif

#endif /* IOT_MQTT_H */
