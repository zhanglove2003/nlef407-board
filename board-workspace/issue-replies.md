# 发布说明
以下仅为 4 条本地评论草稿，未修改 Issue 正文，也未发布评论。待提交 main 并获用户授权后，由维护者核对版本，按编号手动粘贴对应正文至 GitHub。
共同验证：`board-workspace/build-log.md` 末轮整机 BIN 578708 B，SHA-256 `6a62b4e7ffe15c06997cd04071053e60a7cba408890032ad824d0d9ead44be13`；算法、显示、音频、配网、控制台五组主机测试 556/556（88/118/58/72/220）。
固件第三轮复审 P0 11/11 通过（PASS_WITH_P1），另有 3 项非阻断 P1，见 #3、#4。使用示例配置，未烧录；BSP 厂商 Wi-Fi 驱动明文打印凭据问题解决前，不得使用真实业务凭据、不得放行生产网络。
已同步 `docs/API_CONTRACT.md`、`docs/ACCEPTANCE.md`、`docs/CONSOLE_DESIGN.md` 及 `cloud/thing_model.json`。控制和取流未设令牌时的本机白名单为 `127.0.0.1`、`::1`、`localhost`；UNTESTED 项需另获授权验证。

## #1 OLED 动态形象

已实现：`firmware/display.c` 统一合成 128×64 单色画面，复用厂商字节接口刷新脏页。`firmware/avatar.c` 用纯 C 绘制布防、报警、签收表情。报警优先于文字和装饰动画，兼容四行文字，未改 PB2/BOOT1、PB0/PB1 配置。

验证：显示主测 118/118，覆盖越界、清屏和状态切换。整机 BIN 578708 B，未烧录。见 `docs/DISPLAY_AVATAR_DESIGN.md`、`docs/ACCEPTANCE.md` D 组。

UNTESTED：列偏移、残影、实屏帧率及音频与 MQTT 并发时的采样延迟。20–30 FPS 仅为目标。

本回复由自动化代理起草，提交仓库 main 后由维护者确认发布

## #2 纯 WiFi + IMA-ADPCM 流式点歌

已实现：`server/audio_stream.py` 编码授权曲目，`firmware/audio_service.c` 仅经 WiFi 拉流、软解码。8 kHz 单声道 IMA-ADPCM，256 样本含头 144 B/32 ms。点歌与外设分单，预缓冲 accepted 不等于播放。

验证：音频主测 58/58，向量自检 47/47。见 `protocol/audio/ima_block_v1.md` 和 `docs/AUDIO_STREAM_DESIGN.md`。

UNTESTED：真实 socket 吞吐与重连、WM8978 DMA 和 J9 出声、外扩 SRAM 与外部堆余量。

本回复由自动化代理起草，提交仓库 main 后由维护者确认发布

## #3 Android NFC 一碰配网 + Captive Portal

已实现：`firmware/provision_service.c` 用 NFC 短 URI 引导配网。默认随机会话口令、600000 ms 硬超时，EEPROM 双槽 2×112 B。NFC 核验导航所有权，异步签收验清后解锁。

验证：主测 72/72。见 `docs/WIFI_PROVISION_DESIGN.md`（239 行）。P1：主动 stop 后延迟关 AP 成功仍可能安排旧 STA 恢复。

UNTESTED：KEY1 极性、EEPROM/NFC 实写及掉电、AP DHCP/DNS、Android 配网及门户弹窗。BSP 厂商 Wi-Fi 驱动明文打印凭据问题解决前，不得用真实业务凭据或放行生产网络。

本回复由自动化代理起草，提交仓库 main 后由维护者确认发布

## #4 云端统一控制台

已实现：`server/main.py`、`web/index.html` 统一设备控制。`cmd_result` 终态 1/2/3/5，原因见 `cmd_reason`。`X-Console-Token` 鉴权，未配置仅本机可控制和取流。

验证：主测 220/220、服务端 39/39、Web 689 断言及静态终验 PASS。P1：直发缺 `cmd_id` 无关联终态，畸形信封回复取决于外层 ID。MQTT 积压上限 12（4 数据槽＋8 拒收 ID 槽），超出计 dropped，不保证 400。

UNTESTED：真云与浏览器联调、Paho 生命周期及栈水位、风扇负载、报警波形。G18 生产登录与逐设备授权延期。

本回复由自动化代理起草，提交仓库 main 后由维护者确认发布
