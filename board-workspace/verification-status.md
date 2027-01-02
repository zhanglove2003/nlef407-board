# 验证状态矩阵

PR #5 已并入 `main`；2027-01-02 的显示精简（仅温度/湿度、12 px）与 I2C 总线恢复在后续修正 PR 中。Issue #1–#4 保持 open。本次返工按七组固件主机/桩断言汇总，服务端和 Web 单列既有记录。源码行号用于定位，不代表该行已实测。

| 代码实现（PR #5 分支） | 主机/桩验证 | 实板验证（须另获授权） |
|---|---|---|
| 基础监测：[采样与调度](../firmware/app_monitor.c#L876-L906) | algo 88/88；整机链接不是启动验证 | **UNTESTED**：ST-LINK 烧录、冷启动、任务和栈水位，SHT31、三轴、KEY0/KEY1 实际极性与长按 |
| #1 OLED：[合成及列窗口刷新](../firmware/display.c#L88-L168)、[像素裁剪](../firmware/oled_fb.c#L36-L50)、[三态形象（Bloub 蓝云，待机静止）](../firmware/avatar.c#L244-L285) | display 132/132；帧缓冲、越界、状态转换、页/列窗口字节桩 | **UNTESTED**：真实 OLED 首末列与列窗口偏移、残影、帧率、GPIO 刷新耗时和并发采样延迟 |
| #2 音频：[服务端编码](../server/audio_stream.py#L193-L235)、[块流响应](../server/main.py#L417-L436)、[地址解析](../firmware/audio_service.c#L74-L97)、[HTTP 请求头](../firmware/stream_client.c#L61-L93)、[DMA 回填](../firmware/voice_drv.c#L260-L319) | audio 58/58；向量解码、缓冲、上采样、HTTP 桩及仲裁 | **UNTESTED**：隔离网络 HTTP 流播放、并发吞吐/抖动/重传、断线恢复、WM8978/I²S DMA 真实输出与报警抢占 |
| #3 配网：[NDEF](../firmware/nfc_ndef.c#L44-L69)、[厂商 Wi-Fi 接口](../firmware/wifi_manager.c#L114-L182)、[试连与保存](../firmware/provisioning.c#L109-L151)、[双槽](../firmware/config_store.c#L59-L92)、[退出与收尾](../firmware/provision_service.c#L904-L1004) | provision 78/78、provision_service 87/87；NDEF、双槽存储及配网状态机；双线程桩验证停止、迟到 AP/STA 清理与重进 | **UNTESTED**：Wi-Fi/NFC 配网、Android 导航、DHCP/DNS 与手动门户、EEPROM 掉电恢复、退出和重进 |
| #4 控制：[Alink 主题](../firmware/iot_mqtt.c#L53-L55)、[云动作校验](../firmware/cmd_meta.c#L132-L141)、[设备控制](../firmware/app_monitor.c#L521-L532) | console 246/246、mqtt_reject 582/582；覆盖缺 ID、畸形信封、队列过载和停止/重启 | **UNTESTED**：云 MQTT/AMQP 端到端、回执与物理按键、LED、蜂鸣器、风扇负载和保护 |
| 服务端及 Web：[控制与 WS](../server/main.py#L500-L520)、[页面请求及演示隔离](../web/index.html#L1362-L1440) | 既有记录：服务端 39/39；Web 689 断言。模拟回执不代表设备动作 | **UNTESTED**：真浏览器与实板闭环、导航鉴权、控制与音频并发；未验证公网部署 |

## 证据与放行条件

- 本次返工固件主机/桩七组共 **1271/1271**（88 + 132 + 58 + 78 + 246 + 87 + 582），退出码均为 0。配网、配网服务、控制及 MQTT 拒收四组另跑 ASan + UBSan，断言不重复计数。`test_provision_service.c` 与 `test_mqtt_reject.c` 仅用于主机/桩，不进 GN。
- [历史构建记录](build-log.md#L255-L284)中的示例配置整机链接及 BIN 仅对应当时快照；[服务端和 Web 汇总](issue-replies.md#L39-L43)不是本次复跑，不计入固件断言。旧版本串口/烧录记录不能证明本分支已上板。
- 先在待验收版本复跑七组并核对整机链接，复核安全与功能范围，经用户授权后同步 [Issue 正文草案](issue-updates.md)。再按[验收清单](../docs/ACCEPTANCE.md)安排获授权的实板与端到端验收，记录版本、环境、退出码及脱敏证据。
- 2027-01-02 实板补充：ST-LINK 烧录与冷启动已做。SHT31 多次 no ACK 的根因是 SWD 复位发生在 I2C 读事务中、从机一直拉低 SDA，MCU 后续每次探测都超时；`firmware/sensor_drv.c` 在打开 I2C1 前把 PB8/PB9 从 AF4 切回 GPIO、发 9 个 SCL 脉冲 + STOP 再交还 AF4，实板最终烧录启动日志 `init done: sht31=1 lis2dh12=1 nfc=1 pwm=1`，实时读数 `temp_raw 29.10 / humidity 20.78`（[串口日志](live/raw/serial-temp-humid-12px-final-20270102.log)）。OLED 按用户要求只显示 `温度 29.1`、`湿度 20.8` 两行 12 px 文本（`display 132/132`，[帧缓冲预览](live/oled-temp-humidity-20270102.png)）；倾角/正常/故障文字不再显示，报警只由蓝云形象表达。
- 仅限隔离环境 HTTP/数值 IPv4 原型；BSP 明文日志、生产登录/鉴权、逐设备授权和安全传输问题未解决前不得使用真实凭据或接入业务网络。不得据此关闭 Issue 或宣称生产可用。
