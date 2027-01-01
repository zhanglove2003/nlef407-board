# HANDOFF → fw-int-core：task-15 接线约束（暂存）

来源：fw-int-wifi 发给 MainAgent 的消息（2027-01-01，`tree-8ce8d93ad0107eeb / fw-impl / task-15`）。
状态：fw-int-core、fw-int-wifi 当前均不在线（send_message 返回 `entity not found`），消息由 MainAgent 暂存，待集成负责人上线或重新派工时原样转交。

## 原文

> tree-8ce8d93ad0107eeb/fw-impl task-15 接线约束（请转 fw-int-core，当前未见其在线）：portal_task 按工单会调用 sensor_drv_nfc_write_record(data, 实际 TLV 长度 ≤64)，请驱动层负责补零、签收/未知记录保护、与监测任务 I2C 串行；app_monitor 在 provision_service_active() 时应暂停签收，MQTT 以 provision_service_connected() 为门禁；stop() 按约定恢复旧 STA，不是整机 deinit。

## 拆条（便于逐项核对）

1. `sensor_drv_nfc_write_record(const uint8_t *data, size_t len)`：入参是实际 TLV 长度（≤64），驱动层负责补零到页/记录长度。
2. 记录保护区分「签收记录 / 未知记录」两类，分别按工单处理，不得被 portal 写坏。
3. NFC EEPROM 与 SHT31 等共用 I2C：NFC 写必须与监测任务串行，不得插在监测任务读传感器的中间。
4. `app_monitor`：`provision_service_active()` 为真时暂停 NFC 签收（不改锁状态）。
5. MQTT：以 `provision_service_connected()` 为启动/重连门禁；配网临时链路不算 ready。
6. `stop()`：恢复旧 STA 配置，不做整机 deinit。

## 相关代码位置（2027-01-01 19:55 快照）

- `firmware/provision_service.c:14` 已有 `extern int sensor_drv_nfc_write_record(const uint8_t *data, size_t len);`，调用点 `:68`、`:114`。
- `firmware/provision_service.h:22` `provision_service_connected()`、`:27` `provision_service_active()`。
- `firmware/sensor_drv.c:305` 目前只有静态 `nfc_write_page()`，尚无公开的 `sensor_drv_nfc_write_record`。
- `firmware/app_monitor.c`、`app_main.c`、`iot_mqtt.c` 尚未接入上述门禁；`firmware/BUILD.gn` 尚未登记新增源文件。
