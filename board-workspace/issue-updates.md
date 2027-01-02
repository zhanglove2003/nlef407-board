# Issue #1–#4 正文更新草案

**待用户授权后在 GitHub 更新，本文件不自动外发。** 以下四段可分别作为正文；不是发布记录。PR #5 已并入 `main`；2027-01-02 的显示精简与 I2C 总线恢复在后续修正 PR 中。Issue #1–#4 保持 open。本轮固件主机/桩七组共 **1271/1271**，参见[验证状态矩阵](verification-status.md)。先复核待验收版本的回归与整机编译结果，确认安全边界并同步正文，再安排授权实板与端到端验收；不以本稿关闭 Issue 或宣称生产可用。

## #1 OLED：在 128×64 单色屏上合成状态形象与业务文字

### 目标与实现

在不影响监测和报警的前提下显示布防、报警、签收三态。厂商接口并非只支持文字：除字符显示外，还有 `OledWrByte`、`OledSetPos`、`OledDrawBmp` 等。复用厂商初始化及模拟 SPI 字节发送，不新增 GPIO 配置，不改变 PB2/BOOT1、PB0/PB1 的复用或上下拉。

由监测任务统一刷新。纯 C 帧缓冲按 8 页组织，每页 128 列；分屏显示左侧形象和右侧四行文字，配网等场景可切四行文本。报警优先于装饰动画。比较新旧图像，只重发有差异的页：整页失效（初始化、模式切换、文本行变更）时从列 0 下发页地址和 128 B 数据，其余只发该页的变化列窗口，不沿用会强制置低位的厂商定位辅助函数。布防待机与签收完成后保持静止，只有眨眼、事件徽记、报警抖动和签收入场挤压会改画面（实板反馈整屏呼吸/眼动重绘有扫描感，已去除）。

### 验收条件

- [ ] 对照像素裁剪、页面边界、模式切换和报警抢占，确保清屏后无旧画面。
- [ ] 获授权后检查列 0、1、126、127 和页 0、7；记录实际帧率、单页/全帧耗时和音频、MQTT 并发时的采样延迟。50 ms 调度节拍的理论上限约 20 FPS，不承诺 30 FPS。

### 验证状态

- **代码实现**：`firmware/display.c`、`oled_fb.c`、`avatar.c` 合成画面，`app_monitor.c` 调用刷新；见 `docs/DISPLAY_AVATAR_DESIGN.md`。
- **主机/桩验证**：display 118/118，帧缓冲与发送字节桩不等同于真实屏幕。
- **实板验证：UNTESTED**，待授权验证控制器及实屏列偏移、残影、帧率和刷新耗时。
- 代码位置：`feat/issues-1-4`（PR #5），未合入 `main`。

---

## #2 音频：隔离网络内的 Wi-Fi 点歌与 IMA-ADPCM 分块播放

### 目标与实现

仅处理自制或已授权曲目。控制台通过 `POST /api/control` 发点歌动作，MQTT 承载控制而非音频。曲目来自 `GET /api/music/tracks`，板端通过 `GET /api/music/stream/{track_id}` 拉取 HTTP 块流。服务端按请求转码：匹配格式的 WAV 可边读边编码；其他受支持输入走 ffmpeg，当前会先收齐转换输出，不保证所有格式实时边转边播。

协议为 `ima_block_v1`：8 kHz 单声道、4-bit IMA-ADPCM；16 B 小端块头记录序号、实际样本数、初始预测值与步进索引等，不是无头裸流。标称 256 样本：负载 128 B，含 16 B 块头共 144 B/32 ms；纯负载 4000 B/s，含头 **4500 B/s（36 kbit/s）**。未含 HTTP/TCP/串口/Wi-Fi 开销，两者都不是已验证的稳定安全线。 实板吞吐、抖动和重传均为 UNTESTED；须在 MQTT 与遥测并发下实测后再定采样率，变更须重新协商协议。

板端用 16 KiB 压缩环，默认预缓冲约 2 s，按块软解码、插值到 16 kHz，复制到双声道 PCM16，由原语音任务独占 DMA。预缓冲 `accepted` 不代表已播放；播放与其他外设动作分单。

### 安全边界

板端 `stream_client` 仅支持 `http://` + 数值 IPv4，不支持 DNS 域名解析或 TLS/HTTPS；服务端 TLS 反代不能让板端支持 HTTPS。`X-Console-Token` 走明文 HTTP 头，只限隔离实验环境原型，不接入公网或真实业务网络。公网部署前须补 DNS、安全传输（TLS 或等效）、端到端验证和控制台/设备凭证分离。BSP 明文日志、生产登录/鉴权、逐设备授权均为阻断项，未解决前不得使用真实凭据。

### 验收条件

- [ ] 核查块序号、首尾状态、奇数尾块、跨块插值和分片；截断或错误块不输出为有效声音。
- [ ] 实测持续吞吐、缓冲低水位、启动与暂停、断线、抢占和音频/遥测并发，不用理论码率代替稳定性证据。

### 验证状态

- **代码实现**：`server/audio_stream.py`、`server/main.py` 供流；`firmware/audio_service.c`、`stream_client.c`、`audio_stream.c`、`voice_drv.c` 取流及播放。
- **主机/桩验证**：audio 58/58，覆盖块解码、缓冲、HTTP 桩及仲裁。
- **实板验证：UNTESTED**，待授权验证Wi-Fi HTTP 拉流、吞吐抖动、DMA 出声、切歌与报警抢占。
- 代码位置：`feat/issues-1-4`（PR #5），未合入 `main`。

---

## #3 配网：自定义 NFC 引导、Captive Portal 与 EEPROM 存储

### 目标与实现

首次无有效配置或 KEY1 长按 3 s 进入配网，保留 KEY0 布防功能。ESP-12F 通过厂商 `EspWifi*` 接口与自定义串口帧工作，不依赖标准 AT 指令。NFC 写入自定义 NDEF URI `nlef407://setup` 引导用户，不写 Wi-Fi WSC 凭证，不承诺 Android 原生一碰入网或自动弹页。

连接 `NLEF407-Setup`，默认使用临时会话口令；若门户不自动弹出，按屏显 AP 地址手动打开。通过 `/scan`、`/connect` 和 `/status` 完成扫描、提交与状态查询。试连取得 IP 后再写 AT24C02 双槽（2×112 B，余 32 B）。Wi-Fi、互联网和云连接分开判断，不能将云端故障视为密码错误。控制台 URI 只做手机导航，不授予控制权；签收文本与导航记录分开处理。

### 安全与验收条件

- [ ] 保持隔离实验环境，使用虚构输入。厂商 BSP 仍可能明文记录凭据；在日志脱敏、生产登录/鉴权、安全传输和逐设备授权完成前，不得用真实凭据或放行生产网络。
- [ ] 核查错误密码、掉电保留旧配置、门户超时与主动退出；停止后不得遗留旧 STA 重连、重复任务或未关闭的 AP。
- [ ] 验证 DHCP/DNS、手动入口、NFC 写回与签收互不干扰；手机 HTTPS 导航不代表板端支持 HTTPS。

### 验证状态

- **代码实现**：`firmware/provision_service.c`、`wifi_manager.c`、`portal.c`、`nfc_ndef.c`、`config_store.c`。
- **主机/桩验证**：provision 78/78、provision_service 87/87。覆盖状态机、NDEF、模拟存储、停止与重启、迟到 STA 断开及排队 AP/试连清理；桩不代表真实无线链路。
- **实板验证：UNTESTED**，待授权验证KEY1 极性、Android 导航、AP 与门户、EEPROM/NFC 实写及掉电恢复。
- 代码位置：`feat/issues-1-4`（PR #5），未合入 `main`。

---

## #4 控制台：Alink 控制、设备回执与移动 Web 页面

### 目标与实现

以设备的阿里云 Alink 主题为准，不使用通用示例主题。前缀 `/sys/{productKey}/{deviceName}/`；下行 `thing/service/property/set`，入口应答 `thing/service/property/set_reply`，上行 `thing/event/property/post`。温湿度是采样值，LED、风扇和蜂鸣器显示输出状态，不假定有转速或声音传感器。PA8 风扇默认禁用，须另核负载与保护。

- `POST /api/control`：锁定、阈值、灯、风扇、蜂鸣器和音乐动作。HTTP 请求省略 `cmd_id` 时服务端先生成 16 位十六进制 ID；板端收到的 Alink 动作必须有合法 `cmd_id`。缺少 `cmd_id` 的直发 Alink 动作在执行前拒收；可关联外层 `id` 时回 `set_reply.code=400`，不生成虚假执行终态。无法恢复外层 ID 或拒收队列也满时不保证有回复。
- `GET /api/commands`、`GET /api/commands/{cmd_id}` 与 `WS /ws/realtime`：跟踪命令及遥测。平台信封 `id`、HTTP `request_id` 和应用 `cmd_id` 分开；200 或 pending 不是执行完成，按 `cmd_result` 与 `cmd_reason` 判断设备结果。
- `GET /api/music/tracks`、`GET /api/music/stream/{track_id}`：目录与音频流。`/console` 用于导航；`/index.html?demo=1` 纯前端离线演示不代表真云联调。

### 安全与验收条件

- [ ] 控制和取流配置令牌后缺失或无效返回 401；未配置时仅允许本机，非本机返回 403。板端只支持 HTTP 数值 IPv4，`X-Console-Token` 明文传输，反代不能替板端提供 HTTPS。仅用于隔离实验，不用真实凭据；公网部署须先补 DNS/TLS、端到端验证、凭证分离、BSP 日志脱敏、生产登录和逐设备授权。
- [ ] 覆盖缺 ID、重复、过期、畸形信封及满队列，入口拒收不得执行动作。区分平台受理、设备执行、租约到期与物理反馈。
- [ ] 获授权后验证真云收发、手机页面、灯和蜂鸣器、报警抢占、OLED 联动与点歌并发。

### 验证状态

- **代码实现**：`firmware/iot_mqtt.c`、`cmd_meta.c`、`app_monitor.c`、`server/main.py`、`web/index.html`；以返工后的拒收路径为准。
- **主机/桩验证**：console 246/246、mqtt_reject 582/582。服务端 39/39、Web 689 断言为既有记录，不计入固件合计；离线页面与模拟器不证明真机执行。
- **实板验证：UNTESTED**，待授权验证云 MQTT/AMQP 闭环、浏览器联动、实体输出与并发稳定性。
- 代码位置：`feat/issues-1-4`（PR #5），未合入 `main`。
