# 开发板需求记录：Issue #1–#4

以下为正文及评论原文快照，标题、作者与 UTC 时间另列。历史提案以评论中的后续修订为准；文末矩阵区分设计、静态代码和实板证据。

## #1 | feat(oled): 基于现有 128×64 单色 OLED 驱动新增纯 C 动态虚拟形象显示模块

OPEN · 无标签 · SuxinZhang · 创建 2027-01-01T10:39:34Z · 更新 2027-01-01T11:16:37Z

### 正文

## 背景与目标
参考 [meowsora/bloub](https://github.com/meowsora/bloub) 的“状态驱动动态虚拟形象”交互思路，在开发板现有的 1.3 寸 128×64 单色蓝光 OLED 上实现轻量、流畅的原生 1-bit 矢量动态形象（不引入 C++ 渲染引擎或 LVGL），用于直观呈现运输监测仪的实时状态。

## 现有驱动接口与约束核对
已核对 `firmware/sensor_drv.h`、`firmware/sensor_drv.c`、`firmware/stubs/oled.h`、`tools/oled-probe/README.md` 及 `docs/HARDWARE_CONSTRAINTS.md`：
1. **现有接口仅支持文本**：
   - 应用适配层仅提供 `oled_init()` 与 `oled_show_line(int line, const char *text)`（4 行 × 16 列 8×16 ASCII 文本）。
   - 厂商底层驱动（`device/board/newland/nlef407/liteos_m/drivers/oled/include/oled.h`）仅暴露 `OledInit / OledClear / OledDisplayOn / OledDisplayOff / OledShowChar / OledShowString / OledSetPos`，缺少像素级或页位图写入接口。
2. **显存与寻址格式**：128×64 单色页寻址（8 页 × 128 字节，`page = y / 8`，`bit = y % 8`）；逐页写入起点需注意厂商 `OledClear`（`B0+page, 02, 10`）与 `OledSetPos`（低列 `01`）的列偏移差异。
3. **硬件与引脚红线**：
   - 当前采用 GPIO 位翻转 4 线模拟 SPI（`PB0` SCLK、`PF11` MOSI、`PB2` D/C、`PC13` CS，`PB1` RST 未用）。
   - **禁止修改 `PB2`（复用 BOOT1）及 `PB0/PB1` 的上下拉或引脚复用配置**，应继续复用厂商底层写命令/写数据通道，不引入硬件 SPI0/SPI1 冲突。

## 建议实现方案（纯 C 极简缓动绘制）
1. **补齐底层最小位图/页写入接口**：
   - 在适配层新增按页/局部区域刷新的接口（例如 `oled_flush_pages(uint8_t x, uint8_t page_start, uint8_t width, uint8_t page_count, const uint8_t *buf)`），复用厂商底层模拟 SPI 字节发送函数与正确的列起始偏移，不改动现有初始化时序。
   - 仅刷新脏页/局部区域（如左半屏 64×64 = 512 字节），降低 GPIO 模拟 SPI 的刷屏耗时，保证 20–30 FPS 流畅度且不影响传感器采样与云端通信。
2. **原生 1-bit 矢量缓动形象模块（约 150–200 行纯 C）**：
   - 仅实现 `set_pixel`、实心圆、圆角矩形、弧线四个整数图元，配合指数缓动插值（`cur += (target - cur) * k`）实现呼吸起伏、自然眨眼、眼球转向和挤压回弹。
   - 与现有三态状态机联动：
     - `ARMED`（布防待机）：云朵/圆润轮廓轻微呼吸 + 随机眨眼 + 眼球微动
     - 联网/上报中：眼球上移 + 角落圆点加载动画
     - `ALARM`（撞击/倾倒告警）：左右高频微抖 + 告警表情/感叹号闪烁
     - `UNLOCKED`（NFC 签收）：弯月笑眼 + 轻快弹跳
   - 布局支持：左半屏 64×64 形象 + 右半屏 64×64 温度/倾角/状态，或全屏 128×64 表情模式。

## 验收与验证建议
- [ ] 在 `firmware/stubs/oled.h` 同步补齐主机侧最小 stub，保证主机自检编译与单元测试通过（含 1-bit 显存缓冲边界测试与帧状态切换测试）。
- [ ] 保持现有 `oled_show_line()` 行为兼容，不触碰 `PB2`/BOOT1 及 HDF 引脚配置。
- [ ] 实板刷屏帧率、列偏移（`02` vs `01`）及显示效果在获得实板测试授权后于 NOH-MI 实物上验证。

### 评论 1 · zhanglove2003 · 2027-01-01T10:58:54Z

## 方案审查建议（2027-01-01）

方向可行，但建议先修正驱动基线，并补齐显示所有权和性能验证。

### 需修正的事实
厂商源码包 `openharmony-v4.0-release.tar.gz` 内的 `device/board/newland/nlef407/liteos_m/drivers/oled/include/oled.h:54–69` 已公开 `OledWrByte()`、`OledDrawVerticalByte()`、`OledDrawBmp()`、画线和矩形等接口，并非底层仅支持文本。当前仅有文本封装的是本仓库的应用适配层 `firmware/sensor_drv.c:476`。

建议将方案改为：先检查、复用已有绘图/字节接口，再补统一 framebuffer 与带边界检查的局部页刷新适配；不必从零新增一套屏驱动。现有绘图函数也需核对坐标单位、边界及线程安全，不能因接口存在就直接认定可安全复用。

### 建议补充
- **单一显示所有者**：当前 `firmware/app_monitor.c:404` 会刷新四行文本。动画与文本应统一经过显示任务/合成器，避免互相覆盖及命令、数据交错；明确报警信息优先于装饰动画。
- **状态与事件分离**：ARMED/ALARM/UNLOCKED 作为基础状态，联网、切歌、拉灯绳等作为短时事件；定义抢占、恢复和队列合并规则，防止频繁操作积压动画。
- **性能先测后承诺**：20–30 FPS 应标为待实测目标；脏页刷新仍需测 GPIO 位翻转耗时、CPU 占用及并发音频/MQTT 时的采样延迟，动画不得阻塞监测任务。
- **边界与兼容性**：验证 x/页/宽度/页数、缓冲长度、旧图擦除、列偏移以及文本与图形布局；保持 PB2/BOOT1、PB0/PB1 等现有保护约束。
- 固件编译及编译型自测仅在 `opi` 执行；实板显示效果与帧率另行获授权后取证。

本评论为静态方案审查，不代表编译或实板验收通过；未验证的性能、显示效果仍为 **UNTESTED**。

### 评论 2 · SuxinZhang · 2027-01-01T11:04:41Z

收到审查意见，完全同意，现将 #1 方案修订并对齐真实代码基线如下：

1. **驱动复用与边界核查**
   - 不从零重写底层屏驱动，改为先核查 `device/board/newland/nlef407/liteos_m/drivers/oled/include/oled.h:54–69` 已有接口（`OledWrByte()`、`OledDrawVerticalByte()`、`OledDrawBmp()`、画线/矩形）的坐标单位、边界检查与线程安全性，再在其上补统一 framebuffer 与带边界校验的局部页刷新适配，兼容 `firmware/sensor_drv.c:476` 现有文本封装。
2. **单一显示所有者与优先级**
   - 引入统一显示任务/合成器，收口 `firmware/app_monitor.c:404` 四行文本与动态形象渲染，避免命令/数据交错与互相覆盖。
   - 明确优先级：**报警信息 > 业务状态文本 > 装饰性动画**。
3. **状态与事件分离**
   - 基础状态：`ARMED` / `ALARM` / `UNLOCKED`。
   - 短时事件：联网、切歌、拉灯绳、跑去按风扇按钮等，定义抢占、恢复与高频操作队列合并规则，避免动画积压。
4. **验证与约束**
   - 20–30 FPS 标注为待实测目标（`UNTESTED`），先实测脏页 GPIO 位翻转耗时、CPU 占用及并发音频/MQTT 时的采样延迟，确保不阻塞监测任务。
   - 严格保持 `PB2`/BOOT1、`PB0`/`PB1` 等现有保护约束；固件编译及自测仅在 `opi` 执行，实板效果与帧率待授权后取证。

### 评论 3 · zhanglove2003 · 2027-01-01T11:16:37Z

## 第二轮审查补充：统一正文与修订结论

已读上一条修订回复，驱动复用、单一显示所有者和优先级方向已对齐。

仍建议将确认后的方案同步到 issue 正文：正文目前仍写厂商底层仅暴露文本相关接口、缺少像素级或页位图写入接口，但厂商 `oled.h:54–69` 已公开 `OledWrByte()`、`OledDrawVerticalByte()`、`OledDrawBmp()` 等接口。应明确区分“当前应用适配层只封装文本”和“厂商底层已有绘图/字节接口但需核查边界与线程安全”。

建议正文收敛为唯一实施入口，保留评论作为讨论与审查历史，并注明哪些旧假设已被替代，避免后续开发者只按原始正文实现。性能与实板效果仍保持 UNTESTED，不将方案采纳等同于验收通过。

本次仅补评论，未修改正文或代码。

## #2 | feat(audio): 基于纯 WiFi + IMA-ADPCM 软解码的云端控制台流式点歌方案

OPEN · 无标签 · SuxinZhang · 创建 2027-01-01T10:46:43Z · 更新 2027-01-01T11:16:37Z

### 正文

## 背景与目标
支持通过云端控制台远程点播任意歌曲，经开发板内置 WiFi（ESP-12F）流式拉取音频，直接由板载功放口 `J9 (PH2.0 SPK)` 驱动黑色扬声器播放。
- 约束条件：**仅走 WiFi，不使用有线网口（RJ45）**；不依赖本地 16 MB Flash 预存曲库。

## 已确认硬件与驱动基线
依据原理图 `M4-NLEHM-V10_X.pdf`、`WM8978G.pdf` 及《OpenHarmony系统开发实验教程》：
- **音频功放链路**：STM32F407 I2S + I2C1（地址 `0011010`）→ `WM8978`（`SPKVDD=VCC5V`）→ `LOUT2`（Pin 25）/ `ROUT2`（Pin 23）经磁珠 `L12`/`L13` 输出至 `J9 (PH2.0 SPK)` 黑色扬声器（8Ω BTL 约 0.86~0.9W）。
- **现成音频 API**：`audio_init()`、`audio_SPKvol_Set(int val)`、`audio_player_opn/start/pause/stop/close()`、`audio_player_get_dma_addr(int val)`、`audio_player_get_send_status()`、`audio_player_send_status_clear()`（例程 `E2_player` 默认 16 kHz / 16-bit / 双声道 PCM，64 KB/s）。
- **网络与内存资源**：`ESP-12F` 挂载于 `UART3`（教程实测 SFTP 下超过 4 KB/s 易丢包，改用纯 HTTP/TCP 裸流目标窗口为 4~8 KB/s）；片外提供 **1 MB 外部 SRAM**（可用作大环形缓冲）。

## 推荐方案（方案一：纯 WiFi + IMA-ADPCM 实时流式解码）
1. **云端转码推流（FastAPI + ffmpeg）**
   - 控制台点歌后，服务端通过 `ffmpeg` 实时转码为 **8 kHz / 单声道 / 4-bit IMA-ADPCM** 裸流，码率严格控制在 **4 KB/s（32 kbps）**，落在 WiFi 稳定安全线内。
   - 若后续真机实测纯 TCP 稳定吞吐达到 8 KB/s 以上，可平滑切换至 16 kHz 单声道 ADPCM 提升音质。
2. **控制面与数据面**
   - 控制面：MQTT 下发点歌、暂停、切歌、音量调节指令（携带歌名与流地址）。
   - 数据面：ESP-12F 通过 HTTP GET 长连接持续拉取压缩音频流。
3. **板端缓冲与软解码**
   - 在片外 **1 MB SRAM** 中开辟 **64 KB 环形缓冲区**（约 16 秒音频缓冲，预缓冲 2~4 秒后开播，抗 WiFi 抖动）。
   - 固件侧新增纯 C **IMA-ADPCM 软解码器**（约 50 行，零第三方库依赖），解码得到 16-bit 单声道 PCM 后做线性插值上采样（8 kHz → 16 kHz 双声道填充），直接写入 `audio_player_get_dma_addr()` 供 WM8978 DMA 播放，无需改动现有 I2S/PLL 时钟配置。
   - 使用 `audio_SPKvol_Set()` 控制 `J9 SPK` 扬声器输出音量。

## 实施与验收步骤
- [ ] 真机压测 ESP-12F 纯 TCP/HTTP 接收稳定速率（115200 默认波特率基线，以及评估 230400/460800 可行性）。
- [ ] 后端搭建最小 FastAPI + `ffmpeg` 实时转码推流接口（8 kHz 单声道 IMA-ADPCM）。
- [ ] 在远端 `opi` 编译环境实现板端外部 SRAM 环形缓冲 + IMA-ADPCM 软解 + WM8978 DMA 放音，确认 `J9 SPK` 清晰出声且不触碰 `PB2`/BOOT1 等现有引脚配置。
- [ ] 打通控制台 MQTT 点歌 / 切歌 / 停播 / 调音量闭环。

## 后续演进（可选）
链路跑通后，若对高频和人声音质有更高要求，可在同一流式架构下将软解码器原地替换为轻量定点 MP3（如 Helix / `minimp3`，32~48 kbps 单声道）。

### 评论 1 · zhanglove2003 · 2027-01-01T10:58:54Z

## 方案审查建议（2027-01-01）

WiFi 流式播放方向可保留，建议先验证链路，再复用已有解码/播放实现，避免重复建设与音频设备争用。

### 需修正或补充的设计
1. **已有 ADPCM 解码器和 DMA 播放路径**：`firmware/voice_drv.c:64` 已有 IMA-ADPCM 解码，`:143` 已有 WM8978 双缓冲播放，`:214` 初始化并打开播放器。建议抽取公共解码与音频管理层，而不是另开播放器；统一使用当前头文件中的 `AudioInit/AudioPlayerOpen/AudioPlayerGetDmaAddr/AudioSPKvolSet` 等实际 API 名称。
2. **定义报警与音乐的仲裁**：必须只有一个音频设备所有者，规定报警/签收提示如何抢占音乐，以及播报结束后恢复、停止或重新预缓冲的策略，避免两个任务同时 start/stop 或写同一 DMA 缓冲。
3. **写清 ADPCM 线格式**：现有资源编码约定见 `tools/gen_voice_prompts.py:5`，包含 low-nibble-first、每段 predictor/index 复位。服务端与板端需约定容器或块格式、采样率、块长度、初始 predictor、step index、有效样本数及尾块；不能仅凭都叫 IMA-ADPCM 就认定 ffmpeg 输出可直接喂给现有裸 nibble 解码器。建议采用可独立解码的块，便于重连和切歌恢复。
4. **4 KB/s 是音频目标负载，不是已验证的安全吞吐**：先测现有驱动链路在 MQTT、遥测并发时的持续净吞吐、重传/丢帧表现与缓冲水位，并预留协议开销和抖动余量，再确定采样率。SFTP 数据不能直接推出 HTTP 的稳定安全线。
5. **复用真实网络栈**：厂商 `wifi/src/esp_device.c`、`esp_usart.c` 使用自定义串口帧协议，`wifi_sta_netif.c` 对接 STM32 lwIP，并非已确认的标准 AT 透传。HTTP 数据面应优先基于现有 socket 链路实现；波特率调整需确认两端固件都支持，不能只改 STM32 一侧。
6. **外部 SRAM 与缓冲状态机先验证**：确认实际芯片容量、FMC 初始化、地址和可用空间，区分压缩环形缓冲与 DMA PCM 双缓冲；补齐欠载填静音/再缓冲、满缓冲背压、暂停时停止拉取或有界缓存、切歌清空旧数据、EOF 和断线恢复。
7. 云端先以自制或已获授权音频完成闭环；流地址限制为可信服务，明确访问授权，不把长期凭据放进 URL 或日志。

建议分阶段验收：链路压测 → 已知音频解码一致性 → 单路流式播放 → 报警抢占 → 与 OLED/遥测/控制并发稳定性。编译仅用 `opi`，实板播放另行授权；本轮未执行，硬件及性能项为 **UNTESTED**。

### 评论 2 · SuxinZhang · 2027-01-01T11:05:24Z

收到审查意见，完全同意，现将 #2 方案修订并对齐仓库真实实现如下：

1. **复用已有解码与音频链路（单一音频所有者）**
   - 不另起播放器，直接从 `firmware/voice_drv.c`（`:64` IMA-ADPCM 解码、`:143` WM8978 双缓冲播放、`:214` 初始化）抽取公共解码与音频管理层，统一使用实际 API（`AudioInit` / `AudioPlayerOpen` / `AudioPlayerGetDmaAddr` / `AudioSPKvolSet`）。
   - 建立单一音频设备所有者与仲裁策略：**报警/签收提示抢占音乐**，播报结束后按策略执行恢复/重新预缓冲或停止，杜绝多任务并发读写 DMA。
2. **对齐 ADPCM 线格式**
   - 对齐 `tools/gen_voice_prompts.py:5`（low-nibble-first、块内 predictor/index 复位），在服务端与板端约定独立可解码块格式（含采样率、块长度、初始 predictor、step index、有效样本数与尾块标记），不直接将 `ffmpeg` 裸输出喂给现有解码器，确保重连与切歌可干净恢复。
3. **基于真实 lwIP 网络栈与先测后定采样率**
   - 放弃标准 AT 透传假设，HTTP 流数据面直接基于现有厂商 `esp_device.c`/`esp_usart.c` + `wifi_sta_netif.c` 对接的 **STM32 lwIP socket** 实现；波特率不做单边修改。
   - 将 4 KB/s 标注为音频目标负载而非已验证安全线：先实测 MQTT/遥测并发下的持续净吞吐与抖动，再确定最终采样率。
4. **外部 SRAM 缓冲状态机与安全**
   - 先核实外部 SRAM 实际容量、FMC 初始化与可用地址，明确区分压缩环形缓冲与 DMA PCM 双缓冲；补齐欠载静音/再缓冲、满缓冲背压、暂停止拉/有界缓存、切歌清旧、EOF 与断线恢复。
   - 云端先以自制或已获授权音频闭环，流地址限制为可信服务并做访问授权，URL 与日志不含长期凭据。
5. **分阶段验收**
   - 链路压测 → 已知音频解码一致性 → 单路流式播放 → 报警抢占 → 与 OLED/遥测/控制并发稳定性；编译仅用 `opi`，硬件与性能项保持 `UNTESTED` 待授权实测。

### 评论 3 · zhanglove2003 · 2027-01-01T11:16:37Z

## 第二轮审查补充：明确 ADPCM 状态边界

已读修订回复，复用已有音频链路、单一所有者及先测后定码率的方向已对齐。还有一处表述需修正，避免直接影响编码/解码互通：

- `tools/gen_voice_prompts.py:6–7` 的现有约定是 **每条语音素材（clip）开头**将 predictor=0、step_index=0；`firmware/voice_drv.c:103–110` 同样在 clip 初始化时归零。这不是已经实现的独立网络块协议。
- 修订评论中的“块内 predictor/index 复位”容易被理解为块内反复清零。建议准确表述为：**每块开始时从块头装载初始 predictor/index，块内解码时持续更新状态；编码端采用完全一致的块边界与初始状态约定。**若另选每块归零的自定义格式，编码端也必须在同一边界归零，不能仅重置接收端。
- 在实现前补一份唯一线格式说明及配套测试向量：包含格式版本、字段长度/字节序、块长、有效样本数、nibble 顺序、初始状态是否合法，以及首样本计数规则。验证独立解码、尾块和重连后的首块，不把现有 clip 解码器直接等同于已支持分块流。

建议将最终决策同步进 issue 正文，评论保留审查历史。本轮是协议澄清，未实现或测试，相关项仍为 UNTESTED。

## #3 | feat(wifi): Android NFC 一碰配网 + Captive Portal 网页点选 WiFi 方案

OPEN · 无标签 · SuxinZhang · 创建 2027-01-01T10:51:37Z · 更新 2027-01-01T11:16:37Z

### 正文

## 背景与目标
针对 Android 手机，实现“贴一下板载 NFC → 自动连配网热点 → 自动弹出配网网页 → 从扫描列表点选 WiFi 输密码 → 联网成功后动态改写 NFC 为云端控制台 URL”的无感配网体验。

## 已确认硬件基线
- **NFC 模块**：扩展板（`NLE-M4-EXTSENSOR V1.0`）板载 **I2C 无源 NFC Forum Type 2 标签**，支持 STM32 通过 I2C 动态读写 NDEF 记录。
- **WiFi 模块**：`ESP-12F`（ESP8266，挂载于 `UART3`），支持 SoftAP+STA 共存（`AT+CWMODE=3`）与周边 2.4 GHz 热点扫描（`AT+CWLAP`）。
- **持久化存储**：片外 `W25Q128`（16 MB SPI-Flash）与 `AT24C02` EEPROM，可保存 WiFi 凭证。

## 核心流程设计
1. **未配网启动 SoftAP + 写 NFC**
   - 上电检测未保存 WiFi 凭证（或长按按键重配）时，ESP-12F 切入 `AT+CWMODE=3` 开启配网热点（如 `NLEF407-Setup`），预先执行 `AT+CWLAP` 扫描周边 2.4 GHz WiFi 列表缓存。
   - STM32 通过 I2C 往 NFC 标签写入标准 **Wi-Fi WSC NDEF 记录**（`application/vnd.wfa.wsc`）。
2. **Android 一碰连热点 + Captive Portal 自动弹网页**
   - Android 贴 NFC 后系统原生弹窗一键连接 `NLEF407-Setup`。
   - 板端在 AP 模式下运行极简 **DNS 劫持**（UDP 53 将所有域名解析至 `192.168.4.1`）+ **HTTP 302 重定向**，触发 Android 网络探测自动弹出配网网页（同时在 128×64 OLED 上显示热点名与 `192.168.4.1` 兜底）。
3. **网页列表点选 WiFi（无需手打 SSID）**
   - 内嵌约 2~3 KB 纯 HTML+JS 配网页（零外部依赖），通过 `/scan` 拉取 `AT+CWLAP` 扫描结果并按信号强度（RSSI）排序展示，用户直接点选目标 WiFi、输入密码提交（提供刷新列表按钮）。
4. **保存凭证 & 动态切换 NFC 用途**
   - `POST /connect` 提交后将凭证写入 `/root/wifi.cfg`（或 `AT24C02`），切回 STA 模式（`AT+CWMODE=1`）连上路由器并在 OLED 显示 IP。
   - 联网成功后，STM32 通过 I2C 将 NFC 标签内容**动态改写为云端控制台 URI**，实现“未配网一碰配网，已配网一碰直达控制台”。

## 实施与验收清单
- [ ] 验证 STM32 通过 I2C 向 NFC Type 2 标签写入 `application/vnd.wfa.wsc` NDEF 记录及 Android 真机弹窗连接。
- [ ] 实现 ESP-12F `AT+CWMODE=3` SoftAP + UDP 53 极简 DNS 劫持 + HTTP 302 Captive Portal 弹窗。
- [ ] 实现 `/scan`（`AT+CWLAP` 列表）与 `/connect` 极简内嵌配网页及 WiFi 凭证持久化存储。
- [ ] 验证联网成功后动态改写 NFC 为云端控制台 URL；全程在远端 `opi` 编译，不触碰 `PB2`/BOOT1 等受保护引脚配置。

### 评论 1 · zhanglove2003 · 2027-01-01T10:58:55Z

## 方案审查建议（2027-01-01）

建议优先修订 WiFi 驱动前提、NFC 用途共存与失败恢复，再开展实现。

### 关键事实修正：不能默认使用标准 AT 指令
厂商源码包内 `device/board/newland/nlef407/liteos_m/drivers/wifi/src/esp_usart.c:112` 使用 `0x5A 0x4B` 帧头和 `EspUsartSendPacket()`；`esp_device.c` 已有 `EspWifiStaStartScan()`、`EspWifiStaScanResults()`、`EspWifiStaConnect()`、`EspWifiApOpen()`，通过自定义协议控制模块，并由 STM32 lwIP 承接网卡流量。

因此 `AT+CWMODE=3`、`AT+CWLAP` 不能列为当前已确认可用基线。建议优先复用厂商 WiFi API，先核实实板模块固件版本、AP+STA 共存、扫描时的连接影响及 AP 地址/DHCP/DNS 能力；不要未经评估换刷标准 AT 固件，以免破坏现有网络适配。

### 需要补齐的流程
- **NFC 与原签收功能共存**：`firmware/app_monitor.c:342` 持续调用签收轮询；`firmware/sensor_drv.c:317`、`:361` 在命中后清空前四页。新增 WSC/URI 记录前应明确配网模式、业务模式、记录所有权和恢复规则，防止覆盖签收内容，或签收时把控制台 URL 清掉。控制台 URI 只用于导航，不作为授权凭据。
- **KEY0 手势冲突**：现有长按已用于恢复布防；重配网需要独立、明确的进入方式，不能复用同一手势而未定义优先级。
- **Android 兼容性分层**：WSC 一碰连接与 Captive Portal 自动弹页列为需真机矩阵验证的增强体验，不预先承诺全部 Android 可用。保留手动连接热点、OLED 显示地址、浏览器手动打开的完整兜底路径。
- **先试连，成功后提交凭证**：建议状态机为进入配网 → 扫描/提交 → 试连及获取 IP → 验证必要服务可达性 → 原子提交凭证 → 更新 NFC → 关闭配网入口。错误密码、超时、掉电或上云失败分别定义结果，保留旧有效配置及重新进入配网的能力；AP/STA 切换前先给网页明确响应，避免提交结果丢失。
- **配置来源统一**：当前 `firmware/iot_mqtt.c:437` 仍从编译宏读取 WiFi 参数并自动重试。新增持久化必须接入统一配置/网络管理器，避免后台任务与配网任务互相切换连接。
- **协议与安全边界**：明确 SSID/密码字节长度、特殊字符、隐藏 SSID、JSON/HTML 转义、请求体上限和扫描节流；核对厂商串口参数编码的限制。配网 AP 使用每设备凭证/会话授权并设置超时，日志不得输出密码。存储路径、容量、断电一致性和写入寿命应明确，不应把 `/root/wifi.cfg` 与 EEPROM 简单视为可互换实现。

建议先做 AP/扫描/试连最小验证，再叠加 Captive Portal，最后加 NFC 增强。编译仅在 `opi`；未获授权不刷模块固件、不操作实板。当前兼容性和实板行为均为 **UNTESTED**。

### 评论 2 · SuxinZhang · 2027-01-01T11:06:37Z

收到审查意见，非常关键，现将 #3 方案修订并对齐厂商 WiFi 驱动与现有业务约束如下：

1. **修正 WiFi 驱动基线（复用厂商 API，不默认标准 AT）**
   - 移除 `AT+CWMODE=3`/`AT+CWLAP` 基线假设，改为复用厂商 `esp_usart.c`（`0x5A 0x4B` 帧协议）及 `esp_device.c` 已有接口（`EspWifiStaStartScan()`、`EspWifiStaScanResults()`、`EspWifiStaConnect()`、`EspWifiApOpen()`）与 STM32 lwIP；先核实实板模块固件版本、AP+STA 共存、扫描影响及 AP DHCP/DNS 能力，未经评估授权绝不换刷标准 AT 固件。
2. **NFC 模式所有权与 KEY0 防冲突**
   - 明确划分“配网模式”与原业务“签收模式”（`firmware/app_monitor.c:342`、`firmware/sensor_drv.c:317/:361` 命中后清空前四页）的记录所有权与恢复规则，防止互覆盖；控制台 URI 仅用于导航，不含授权凭据。
   - 不复用已用于恢复布防的 `KEY0` 长按，为重配网设计独立进入方式与优先级。
3. **统一配置管理与原子试连状态机**
   - 引入统一配置/网络管理器替换 `firmware/iot_mqtt.c:437` 编译宏读取，避免后台重连与配网任务互相切网。
   - 采用“进入配网 → 扫描/提交 → 先向网页返回明确响应再切换 → 试连拿 IP → 验证服务可达 → 原子提交凭证 → 更新 NFC → 退出配网”状态机；密码错误/超时/掉电/上云失败均保留旧有效配置并支持重进。
   - 明确唯一持久化介质的存储路径、容量、断电一致性与擦写寿命（不将 `/root/wifi.cfg` 与 EEPROM 混同）。
4. **兼容性分层与安全边界**
   - WSC 一碰连网与 Captive Portal 标为需真机矩阵验证的增强体验（`UNTESTED`），完整保留“手动连热点 + OLED 显示地址 + 手动开浏览器”兜底路径。
   - 补齐 SSID/密码字节长度、特殊字符、隐藏 SSID、JSON/HTML 转义、请求体上限、扫描节流、每设备 AP 凭证/超时及日志脱敏。
5. **实施顺序**
   - AP/扫描/试连最小验证 → 叠加 Captive Portal → 叠加 NFC 增强；编译仅在 `opi`，未获授权不刷固件、不操作实板。

### 评论 3 · zhanglove2003 · 2027-01-01T11:16:37Z

## 第二轮审查补充：分离配网成功与上云成功

已读修订回复，厂商 WiFi API、NFC 所有权及 KEY0 防冲突的调整已对齐。建议再明确以下两点：

### 1. 不把上云失败一律等同于 WiFi 凭证无效
当前修订状态机将服务可达验证放在凭证提交之前，并写明上云失败保留旧配置。这样在新 WiFi 凭证正确、但云端服务故障或暂时不可达时，可能回滚本来有效的网络配置。

建议分别建模并反馈：
- WiFi 关联及获取 IP 是否成功；
- 互联网/DNS 是否可达；
- 云端服务是否已连接或设备是否已绑定。

明确凭证提交的具体条件，建议有效 WiFi 凭证可以持久化；云端暂不可达单列为离线/待重试，不自动判成密码错误或强制回滚。若产品要求必须完成上云验证才提交，也应明确超时、离线兜底及用户反馈。首次配网没有旧配置时，要单独规定恢复入口，不能只写保留旧配置。

### 2. 同步正文，消除 AT 基线冲突
issue 正文目前仍保留 `AT+CWMODE=3`、`AT+CWLAP` 等原始设计。建议将已确认的厂商自定义协议/API 路线、能力待验证项和修订状态机同步至正文，旧假设只保留在讨论历史中，避免执行时出现两套依据。

本次仅补评论，不修改正文、不操作设备；实板与兼容性项仍为 UNTESTED。

## #4 | feat(console): 云端统一控制台（音乐点歌集成 + 灯光/风扇/蜂鸣器控制 + SHT31 温湿度显示）

OPEN · 无标签 · SuxinZhang · 创建 2027-01-01T10:51:58Z · 更新 2027-01-01T11:16:37Z

### 正文

## 背景与目标
构建移动端优先的统一云端 Web 控制台（对接 NFC 配网成功后的直达 URL 与 Issue #2 纯 WiFi 流式点歌服务），支持在 Android 手机浏览器中一站式控制板载外设、点播云端音乐并实时查看环境温湿度。

## 控制台功能模块
1. **音乐点歌区**（对接 Issue #2）
   - 歌单/点播、播放/暂停/切歌、`J9 SPK` 扬声器音量滑块。
2. **外设按钮控制区**
   - **灯光控制**：开关（若接 PWM 可扩展亮度调节），对应扩展板暖白光 LED。
   - **风扇控制**：开关/档位控制（映射至空闲 GPIO/PWM 引脚，严禁触碰 `PB2`/BOOT1 等受保护引脚）。
   - **蜂鸣器控制**：开关/提示音触发，对应板载 5020 蜂鸣器（`PF8` / `TIM13_CH1`，HDF PWM 1，4 kHz）。
3. **环境监控区**
   - 实时显示板载 **SHT31** 采集的温度与湿度数据（卡片定时刷新）。
4. **OLED 虚拟形象联动与互动小动画**（对接 Issue #1）
   - **开/关灯动画**：在控制台操作灯光时，128×64 OLED 上的像素虚拟形象会播放**拉一下灯**（拉动开关/灯绳）的小动画。
   - **开/关风扇动画**：在控制台操作风扇时，像素虚拟形象会播放**跑去按按钮**的小动画，同步风扇状态变化。
   - **其他联动提示**：播歌或切换其他外设状态（如蜂鸣器）时，在 128×64 OLED 上同步切换虚拟形象状态或简短提示。

## 通信协议设计（统一 MQTT 主题）
- **下行控制**（如 `nlef407/cmd/actuator`）：统一 JSON 负载 `{"target": "led" | "fan" | "buzzer", "action": "on" | "off" | "level", "value": 0..100}`，便于后续无痛扩展新外设。
- **上行状态与遥测**（如 `nlef407/state`）：板端执行控制指令后立即回传各外设真实状态，并周期上报 SHT31 温湿度；前端按钮严格以板端回传状态为准，防止网页与硬件脱节。

## 实施与验收清单
- [ ] 明确风扇实接引脚映射（确认不冲突现有外设及 `PB2`/BOOT1），完成 LED、风扇、5020 蜂鸣器（`PF8`/`TIM13_CH1`）与 SHT31 的板端统一控制/采集封装。
- [ ] 定义并打通 MQTT 控制下行与状态/温湿度上行主题（与 Issue #2 点歌控制复用同一 MQTT 连接）。
- [ ] 完成适配 Android 浏览器的单页 Web 控制台（集成点歌、灯光/风扇/蜂鸣器按钮、SHT31 温湿度实时卡片）。
- [ ] 完成 OLED 像素虚拟形象联动小动画：控制台开/关灯触发“拉一下灯”动画，开/关风扇触发“跑去按按钮”动画，播歌/切换外设状态同步显示。
- [ ] 端到端真机联调：Android 碰 NFC 打开控制台 → 控制灯光/风扇/蜂鸣器 + 触发 OLED 动画 + 查看温湿度 + 点歌并发运行稳定；在远端 `opi` 完成固件编译验证。

### 评论 1 · zhanglove2003 · 2027-01-01T10:58:54Z

## 方案审查建议（2027-01-01）

统一控制台方向合理，建议先明确控制权和兼容契约，再接动画、音乐等增强能力。

### 需要优先解决
1. **灯光/蜂鸣器不能绕过现有状态机直接操作**：`firmware/app_monitor.c:447` 会按布防、报警、签收状态持续驱动暖白 LED 和蜂鸣器。网页直接写 GPIO/PWM 会被下一轮覆盖。应引入统一外设仲裁，明确报警、人工控制、默认状态的优先级和超时；如需改变原报警行为，须单独取得批准。若新增灯不是现有 PF9 暖白 LED，应明确独立接线和驱动映射。
2. **复用现有阿里云物模型链路**：`firmware/iot_mqtt.c:58` 使用 Alink 主题，`server/main.py:269` 通过 SetDeviceProperty 下发，当前 `docs/API_CONTRACT.md` 是统一契约。`nlef407/cmd/actuator` 等主题只能作为待评估示例，不能默认现有连接可以直接发布/订阅；优先扩展物模型、API、后端和模拟器，并核对主题权限、长度和负载上限。
3. **区分三种结果**：云端接收、板端执行、真实物理反馈不能混为一谈。按钮显示 pending/成功/拒绝/超时，带命令 ID、设备标识、有效期和状态版本，支持去重及重连同步。GPIO/PWM 回读最多证明输出状态，不能证明风扇真的转动；无转速反馈时应准确标注。

### 建议补充
- 风扇先确认实际负载、电压、电流、MOS/驱动及感性负载保护、PWM 适配、默认关断和 GPIO 冲突；未核实时不承诺档位可调，不得直接以 MCU GPIO 驱动电机。
- 复用现有 SHT31 采样与上报，不为控制台另起采样循环。添加数据时间戳、有效性、过期/离线提示，旧值不能一直显示成实时正常数据。
- OLED 动画由统一显示任务接收外设执行事件，拒绝/超时不能播放成功动画；报警可抢占装饰动画，快速连续操作应合并，避免事件队列堆积。基础控制验收不必与动画交付强绑定。
- 蜂鸣器等瞬时动作应防止 retained/过期命令在重连后重放；MQTT 回调只投递任务，禁止阻塞执行动画或播放。
- 控制台补齐用户登录、设备授权、控制限流及必要审计。NFC URL 仅定位设备页面，不含长期密钥，也不等于拥有设备控制权；音乐流地址同样需可信来源和访问授权。

建议实施顺序：设备/协议与资源归属确认 → 模拟器和 Web 最小控制闭环 → 授权实板控制及遥测 → 配网/音乐接入 → OLED 联动及并发稳定性。分别记录执行、独立复审、远端生效与正式实测，不以模拟成功替代真机通过。

本评论为静态方案审查，未改代码、未操作实板；编译仅允许在 `opi`，缺证项保持 **UNTESTED**。

### 评论 2 · SuxinZhang · 2027-01-01T11:07:14Z

收到审查意见，完全同意，现将 #4 方案修订并对齐仓库契约与安全约束如下：

1. **统一外设仲裁（不绕过现有状态机）**
   - 不由网页直接写 GPIO/PWM 覆盖 `firmware/app_monitor.c:447` 的布防/报警/签收输出，改为引入统一外设仲裁层，明确 **报警 > 人工控制 > 默认状态** 的优先级与人工控制超时；改变原报警行为需单独审批。灯光先确认是复用现有 `PF9` 暖白 LED 还是独立接线。
2. **复用阿里云物模型 Alink 链路**
   - 放弃 `nlef407/cmd/actuator` 示例主题，直接沿用现有 `firmware/iot_mqtt.c:58`（Alink）、`server/main.py:269`（`SetDeviceProperty`）与 `docs/API_CONTRACT.md` 契约，同步扩展物模型、后端 API 与模拟器并核对权限和负载上限。
3. **区分三态结果与硬件安全**
   - 命令携带 `cmd_id`、设备标识、有效期与状态版本，支持去重与重连同步；界面明确区分“云端接收（pending）/ 板端执行（成功/拒绝/超时）/ 物理反馈”，无转速传感器时风扇仅标注输出状态。
   - **风扇安全**：先核实负载电压电流、MOS/驱动电路及感性负载保护、PWM 适配、默认关断与引脚冲突，**严禁 MCU GPIO 直接驱动电机**；未核实前不承诺档位可调。
   - 复用现有 SHT31 采样上报并补时间戳与离线/过期提示；蜂鸣器等瞬时命令防 retained/过期重放；MQTT 回调仅投递任务，禁止阻塞。
4. **OLED 联动与安全鉴权**
   - 拉灯绳、跑去按风扇按钮等动画由统一显示任务根据**确认执行事件**触发（拒绝/超时不播成功动画），可被报警抢占、快速连续操作合并，且与基础控制验收解耦。
   - 控制台补齐用户登录、设备授权、限流与审计；NFC URL 仅定位页面，音乐流地址限定可信来源与访问授权，均不含长期密钥。
5. **分阶段实施**
   - 协议与资源归属确认 → 模拟器与 Web 最小控制闭环 → 授权实板控制及遥测 → 配网/音乐接入 → OLED 联动与并发稳定性；编译仅在 `opi`，所有未实测项保持 `UNTESTED`。

### 评论 3 · zhanglove2003 · 2027-01-01T11:16:37Z

## 第二轮审查补充：把命令元数据落实到 Alink 契约

已读修订回复，外设仲裁、沿用 Alink、区分执行与物理反馈等方向已对齐。剩余重点是把命令元数据从原则变成可实现协议：

- 明确 `cmd_id`、有效期、状态版本分别承载在物模型属性、自定义服务入参，还是其他经平台支持的消息结构；不能只写沿用 SetDeviceProperty 就默认可任意附加字段。若使用物模型扩展，需同步云端定义、服务端校验、固件解析及模拟器。
- 分清平台请求 ID、应用命令 ID、设备执行回执 ID 的映射关系；现有 property/set 接收回复不应直接等同于执行完成。定义 accepted/pending、applied、rejected、expired、timeout 等状态的产生方与关联规则。
- 明确有效期依赖的时间基准，以及设备无可信时钟时如何处理；状态版本应说明重启后的区分方式，避免重启归零后把旧状态误认成新状态。
- 建议补一组完整时序/消息样例：正常执行、重复命令、命令过期、断线重连、设备重启及报警抢占时，前端各自展示什么状态。去重保留窗口与断电后的行为也需明确。

建议将最终字段表、回执语义及兼容策略同步到 `docs/API_CONTRACT.md` 与 issue 正文，再开始多端实现。本次只补充方案评论，未修改契约或代码，未测试项保持 UNTESTED。

## 需求追溯矩阵

**核对边界**：按两轮审查后的要求编号，同一要求重复出现只计一次。原文行号指本页上半部，代码行号指核对时的工作树；下表为静态证据，不是编译、实机或云端验收报告。

已实现＝该行限定层次有具体代码或契约；部分＝仅部分链路或细节落实；未实现＝仅设计或没有对应行为；待实板＝需真实设备、手机或云环境取证。独立模块和模拟器即使已实现，也不代表接入整机。

| Issue | 总数 | 已实现 | 部分 | 未实现 | 待实板 |
|---|---:|---:|---:|---:|---:|
| #1 | 9 | 6 | 2 | 0 | 1 |
| #2 | 15 | 10 | 3 | 0 | 2 |
| #3 | 18 | 7 | 8 | 1 | 2 |
| #4 | 20 | 12 | 6 | 1 | 1 |
| 合计 | 62 | 35 | 19 | 2 | 6 |

依据：[docs/API_CONTRACT.md:58-108](../docs/API_CONTRACT.md#L58-L108)、[docs/ACCEPTANCE.md:56-91](../docs/ACCEPTANCE.md#L56-L91)、[docs/DISPLAY_AVATAR_DESIGN.md:5-16](../docs/DISPLAY_AVATAR_DESIGN.md#L5-L16)、[docs/AUDIO_STREAM_DESIGN.md:5-16](../docs/AUDIO_STREAM_DESIGN.md#L5-L16)、[docs/WIFI_PROVISION_DESIGN.md:5-17](../docs/WIFI_PROVISION_DESIGN.md#L5-L17)、[docs/CONSOLE_DESIGN.md:5-15](../docs/CONSOLE_DESIGN.md#L5-L15)、[protocol/audio/ima_block_v1.md:5-36](../protocol/audio/ima_block_v1.md#L5-L36)。API 指统一契约，D1–G5 指验收清单编号；左列 D01–G20 为本表独立编号。

| Issue 编号 | 原文要求（摘要） | 实现位置（文件:行号） | 契约/验收条目 | 状态 |
|---|---|---|---|---|
| #1 · D01 | 复核厂商图元、页坐标、锁和列偏移；复用字节接口，不另改 SPI 或 PB0/1/2（原文 L12–22,49–51,67） | [firmware/display.c:111-124](../firmware/display.c#L111-L124)<br>[firmware/stubs/oled.h:20-29](../firmware/stubs/oled.h#L20-L29)<br>[firmware/include/app_config.h:115-119](../firmware/include/app_config.h#L115-L119) | 显示 §2.2、§5；D1 | 已实现 |
| #1 · D02 | 128×64 单色 framebuffer；越界裁剪，合成后比对脏页，固定 128 B 页源消除外部长度歧义（原文 L19,25–27,57） | [firmware/oled_fb.h:7-24](../firmware/oled_fb.h#L7-L24)<br>[firmware/oled_fb.c:17-58](../firmware/oled_fb.c#L17-L58)<br>[firmware/display.c:88-147](../firmware/display.c#L88-L147) | 显示 §3.1、§5；D1/D2 | 已实现 |
| #1 · D03 | 纯 C 整数像素、圆、圆角矩形、弧线及定点缓动，无 C++/LVGL（原文 L28–29） | [firmware/oled_fb.c:36-48](../firmware/oled_fb.c#L36-L48)<br>[firmware/oled_fb.c:114-134](../firmware/oled_fb.c#L114-L134)<br>[firmware/oled_fb.c:199-239](../firmware/oled_fb.c#L199-L239)<br>[firmware/avatar.c:50-96](../firmware/avatar.c#L50-L96) | 显示 §3.2–3.3；D1 | 已实现 |
| #1 · D04 | 布防呼吸与眼动、联网抬眼和加载点、告警抖动、签收笑眼弹跳（原文 L29–34） | [firmware/avatar.c:3](../firmware/avatar.c#L3)<br>[firmware/avatar.c:64-96](../firmware/avatar.c#L64-L96)<br>[firmware/avatar.c:110-123](../firmware/avatar.c#L110-L123)<br>[firmware/avatar.c:149-185](../firmware/avatar.c#L149-L185) | 显示 §4；D1/D2 | 部分 |
| #1 · D05 | 左 64×64 形象＋右读数；兼容四行文本，清理旧帧，告警文字优先（原文 L35,39,54） | [firmware/display.h:6-17](../firmware/display.h#L6-L17)<br>[firmware/display.c:43-109](../firmware/display.c#L43-L109)<br>[firmware/host_test/test_display.c:331-398](../firmware/host_test/test_display.c#L331-L398) | 显示 §4–5；D1/D2 | 已实现 |
| #1 · D06 | 基础状态与限时事件分离，同类合并不续期，告警清除装饰、到期恢复（原文 L54–57,68–73） | [firmware/avatar.h:6-23](../firmware/avatar.h#L6-L23)<br>[firmware/avatar.c:21-48](../firmware/avatar.c#L21-L48)<br>[firmware/avatar.c:64-70](../firmware/avatar.c#L64-L70)<br>[firmware/display.c:63-86](../firmware/display.c#L63-L86) | 显示 §4；D2 | 已实现 |
| #1 · D07 | 补齐桩、边界/覆盖/页命令、三态切换和优先级主机测试（原文 L38,57） | [firmware/stubs/oled.h:27-29](../firmware/stubs/oled.h#L27-L29)<br>[firmware/host_test/test_display.c:59-147](../firmware/host_test/test_display.c#L59-L147)<br>[firmware/host_test/test_display.c:200-257](../firmware/host_test/test_display.c#L200-L257)<br>[firmware/host_test/test_display.c:266-430](../firmware/host_test/test_display.c#L266-L430) | 显示 §7；D1/D2 | 已实现 |
| #1 · D08 | 业务状态、读数、开机文字与补充动画统一进入单一显示所有者（原文 L39,54,69–70） | [firmware/display.c:16-43](../firmware/display.c#L16-L43)<br>[firmware/app_monitor.c:404-440](../firmware/app_monitor.c#L404-L440)<br>[firmware/app_monitor.c:572-575](../firmware/app_monitor.c#L572-L575)<br>[firmware/sensor_drv.c:476-504](../firmware/sensor_drv.c#L476-L504)<br>[firmware/BUILD.gn:8-16](../firmware/BUILD.gn#L8-L16) | 显示 §4–6；D3 | 部分 |
| #1 · D09 | 实屏列偏移 00/01/02、残影、帧率及 GPIO/CPU 成本；音频与 MQTT 并发时不拖慢采样（原文 L27,40,56,75–76） | [firmware/display.c:111-147](../firmware/display.c#L111-L147)<br>[firmware/include/app_config.h:42-44](../firmware/include/app_config.h#L42-L44) | 显示 §6；D3 | 待实板 |
| #2 · E01 | 首期仅自制/授权曲目：目录白名单、曲目列表、发流前确认可解码，非任意外部 URL（原文 L97–98,107–109,120,140,158） | [server/tools/make_demo_audio.py:55-73](../server/tools/make_demo_audio.py#L55-L73)<br>[server/audio_stream.py:264-311](../server/audio_stream.py#L264-L311)<br>[server/main.py:352-356](../server/main.py#L352-L356)<br>[server/main.py:414-432](../server/main.py#L414-L432) | 音频 §7；API:202–218；E1 | 已实现 |
| #2 · E02 | WAV/ffmpeg 转单声道 PCM16，然后实时编码自定义块，不直接透传容器（原文 L107–108,120,136） | [server/audio_stream.py:193-236](../server/audio_stream.py#L193-L236)<br>[server/main.py:414-432](../server/main.py#L414-L432) | 音频 §7；E1 | 部分 |
| #2 · E03 | 固定 8 kHz、标称 256 样本、16 B 小端头，负载 4000 B/s；bitrate_bps 含头 36000（原文 L108,136–137,152,155,169–170） | [protocol/audio/ima_block_v1.md:5-30](../protocol/audio/ima_block_v1.md#L5-L30)<br>[server/audio_stream.py:18-25](../server/audio_stream.py#L18-L25)<br>[server/audio_stream.py:264-290](../server/audio_stream.py#L264-L290)<br>[firmware/ima_adpcm.h:8-23](../firmware/ima_adpcm.h#L8-L23)<br>[server/tests/test_audio_stream.py:165-169](../server/tests/test_audio_stream.py#L165-L169) | API:204–235；E1/E2 | 已实现 |
| #2 · E04 | 区别 clip 起始清零与网络逐块载入 predictor/index；块内连续、首状态不输出、低 nibble 优先、奇尾填充（原文 L136,152,168–170） | [server/audio_stream.py:83-123](../server/audio_stream.py#L83-L123)<br>[firmware/ima_adpcm.c:79-122](../firmware/ima_adpcm.c#L79-L122)<br>[protocol/audio/ima_block_v1.md:21-30](../protocol/audio/ima_block_v1.md#L21-L30) | 音频 §3；E2 | 已实现 |
| #2 · E05 | 检验 magic/版本/长度/索引/尾块/首块/序号，拒绝坏块；用独立非零起点和错误向量验互通（原文 L136,157,170） | [firmware/ima_adpcm.c:25-77](../firmware/ima_adpcm.c#L25-L77)<br>[firmware/audio_stream.c:184-236](../firmware/audio_stream.c#L184-L236)<br>[firmware/host_test/test_audio.c:67-155](../firmware/host_test/test_audio.c#L67-L155)<br>[server/tests/test_audio_stream.py:26-115](../server/tests/test_audio_stream.py#L26-L115)<br>[protocol/audio/ima_block_v1.md:38-57](../protocol/audio/ima_block_v1.md#L38-L57) | 块协议 §错误与恢复；E2 | 已实现 |
| #2 · E06 | 区分压缩环和 PCM；满环背压、暂停、欠载静音再缓冲、EOF、跨块插值至 16 kHz 双声道（原文 L114–115,139,157） | [firmware/audio_stream.h:17-51](../firmware/audio_stream.h#L17-L51)<br>[firmware/audio_stream.c:32-97](../firmware/audio_stream.c#L32-L97)<br>[firmware/audio_stream.c:170-182](../firmware/audio_stream.c#L170-L182)<br>[firmware/audio_stream.c:240-276](../firmware/audio_stream.c#L240-L276)<br>[firmware/host_test/test_audio.c:167-321](../firmware/host_test/test_audio.c#L167-L321) | 音频 §4–5；E2 | 已实现 |
| #2 · E07 | 独立 HTTP GET 数据面：请求头鉴权、分片合并、chunked/长度/关闭定界（原文 L112,138,154,158） | [firmware/stream_client.h:13-46](../firmware/stream_client.h#L13-L46)<br>[firmware/stream_client.c:61-94](../firmware/stream_client.c#L61-L94)<br>[firmware/stream_client.c:144-185](../firmware/stream_client.c#L144-L185)<br>[firmware/stream_client.c:234-352](../firmware/stream_client.c#L234-L352)<br>[firmware/host_test/test_audio.c:449-490](../firmware/host_test/test_audio.c#L449-L490) | 音频 §6；E1/E2 | 已实现 |
| #2 · E08 | 提示抢音乐、结束后按意图再预缓冲或保持停止，epoch 作废旧数据（原文 L135,150） | [firmware/audio_arbiter.h:7-24](../firmware/audio_arbiter.h#L7-L24)<br>[firmware/audio_arbiter.c:8-63](../firmware/audio_arbiter.c#L8-L63)<br>[firmware/host_test/test_audio.c:323-345](../firmware/host_test/test_audio.c#L323-L345) | 音频 §5；E4 | 已实现 |
| #2 · E09 | Web 歌单/播放、暂停、下一首、停止、音量；按 track_id 经 Alink 下发，不传任意流地址（原文 L111,122,136,150） | [web/index.html:592-626](../web/index.html#L592-L626)<br>[web/index.html:1645-1666](../web/index.html#L1645-L1666)<br>[server/main.py:218-229](../server/main.py#L218-L229)<br>[server/main.py:462-493](../server/main.py#L462-L493)<br>[cloud/thing_model.json:929-962](../cloud/thing_model.json#L929-L962) | API:69–74；E1/E3 | 已实现 |
| #2 · E10 | 模拟器：预缓冲 accepted，再 applied；缺曲目、流不可用、预取超时按原因拒绝或过期（原文 L111–112,122,139,157） | [server/main.py:484-490](../server/main.py#L484-L490)<br>[server/simulator.py:90-116](../server/simulator.py#L90-L116)<br>[server/simulator.py:145-155](../server/simulator.py#L145-L155)<br>[server/simulator.py:218-237](../server/simulator.py#L218-L237)<br>[firmware/cmd_meta.h:20-39](../firmware/cmd_meta.h#L20-L39) | API:167–174；E3 | 已实现 |
| #2 · E11 | WiFi/lwIP 可信源拉流、2–4 s 预缓冲、暂停止拉和切歌清旧，不依赖有线网络或板载曲库（原文 L98,112,114,138–139,154–157） | [firmware/audio_service.c:18-24](../firmware/audio_service.c#L18-L24)<br>[firmware/audio_service.c:43-53](../firmware/audio_service.c#L43-L53)<br>[firmware/audio_service.c:74-132](../firmware/audio_service.c#L74-L132)<br>[firmware/audio_service.c:213-351](../firmware/audio_service.c#L213-L351)<br>[firmware/audio_service.c:390-402](../firmware/audio_service.c#L390-L402)<br>[firmware/audio_service.c:470-498](../firmware/audio_service.c#L470-L498) | 音频 §4–6；E4 | 已实现 |
| #2 · E12 | 复用 WM8978、单所有者及 DMA 双缓冲，音量控制 J9，提示和音乐共享解码/播放路径（原文 L102–103,115–116,121–122,134–135,149–150） | [firmware/voice_drv.c:97-147](../firmware/voice_drv.c#L97-L147)<br>[firmware/voice_drv.c:238-348](../firmware/voice_drv.c#L238-L348)<br>[firmware/ima_adpcm.c:79-122](../firmware/ima_adpcm.c#L79-L122)<br>[firmware/audio_service.c:144-211](../firmware/audio_service.c#L144-L211)<br>[firmware/audio_service.c:397-404](../firmware/audio_service.c#L397-L404) | 音频 §5；E4 | 部分 |
| #2 · E13 | 确认外扩 SRAM、FMC 初始化/地址和余量，测 UART3 115200 基线及 MQTT 并发吞吐、重传、抖动、水位（原文 L104,109,114,119,137–139,154–157） | [firmware/audio_stream.h:17-36](../firmware/audio_stream.h#L17-L36)<br>[firmware/wifi_manager.c:112-128](../firmware/wifi_manager.c#L112-L128)<br>[protocol/audio/ima_block_v1.md:30](../protocol/audio/ima_block_v1.md#L30) | 音频 §4、§6、§8；E4 | 待实板 |
| #2 · E14 | 测试 J9 清晰出声、音量、停播、切换、报警/签收抢占、断网重连、并发遥测及 OLED，不改受保护引脚（原文 L97,102,119–122,142,160） | [firmware/audio_arbiter.c:8-63](../firmware/audio_arbiter.c#L8-L63)<br>[firmware/app_monitor.c:217-242](../firmware/app_monitor.c#L217-L242)<br>[firmware/include/app_config.h:115-119](../firmware/include/app_config.h#L115-L119) | 音频 §8；E4 | 待实板 |
| #2 · E15 | 接入真实业务入口、下一首选择和断网恢复（原文 L111–112,121–122,139,157） | [firmware/app_main.c:26-47](../firmware/app_main.c#L26-L47)<br>[firmware/BUILD.gn:8-16](../firmware/BUILD.gn#L8-L16)<br>[firmware/audio_service.c:435-449](../firmware/audio_service.c#L435-L449)<br>[firmware/audio_service.c:479-498](../firmware/audio_service.c#L479-L498)<br>[server/simulator.py:181-188](../server/simulator.py#L181-L188)<br>[web/index.html:609-611](../web/index.html#L609-L611) | API:70–72；E3/E4 | 部分 |
| #3 · F01 | 纠正标准 AT 假设：串口自定义帧，复用 EspWifiSta / Ap API 与 lwIP，不刷模块（原文 L181–191,202–205,214–216,233,264） | [firmware/wifi_manager.h:6-32](../firmware/wifi_manager.h#L6-L32)<br>[firmware/wifi_manager.c:100-184](../firmware/wifi_manager.c#L100-L184)<br>[firmware/provision_service.c:294-337](../firmware/provision_service.c#L294-L337) | 配网 §3.2；F2/F3 | 已实现 |
| #3 · F02 | 64 B 放不下 WSC，改短 nlef407://setup 引导；Text/URI 分型，导航无授权（原文 L191–194,202,221,242） | [docs/WIFI_PROVISION_DESIGN.md:19-45](../docs/WIFI_PROVISION_DESIGN.md#L19-L45)<br>[firmware/nfc_ndef.h:8-29](../firmware/nfc_ndef.h#L8-L29)<br>[firmware/nfc_ndef.c:39-68](../firmware/nfc_ndef.c#L39-L68)<br>[firmware/nfc_ndef.c:71-113](../firmware/nfc_ndef.c#L71-L113)<br>[firmware/host_test/test_provision.c:19-52](../firmware/host_test/test_provision.c#L19-L52) | API:295；F1 | 已实现 |
| #3 · F03 | 无配置自动进入、首次失败可重进；KEY1 独立重配，保留 KEY0 恢复布防（原文 L190,220,236,261） | [firmware/provision_service.c:272-292](../firmware/provision_service.c#L272-L292)<br>[firmware/provision_service.c:630-674](../firmware/provision_service.c#L630-L674)<br>[firmware/app_monitor.c:499-516](../firmware/app_monitor.c#L499-L516)<br>[firmware/app_main.c:26-41](../firmware/app_main.c#L26-L41) | 配网 §5；F3 | 部分 |
| #3 · F04 | 门户：AP 地址绑定 HTTP/80 与 DNS/53，返回本地 A、HTTP 302，支持手动浏览器（原文 L193–196,203–204,221,242） | [firmware/portal.c:226-234](../firmware/portal.c#L226-L234)<br>[firmware/portal.c:259-288](../firmware/portal.c#L259-L288)<br>[firmware/provision_service.c:301-337](../firmware/provision_service.c#L301-L337)<br>[firmware/provision_service.c:442-453](../firmware/provision_service.c#L442-L453)<br>[firmware/provision_service.c:545-595](../firmware/provision_service.c#L545-L595) | 配网 §8；F2/F3 | 已实现 |
| #3 · F05 | OLED 兜底显示热点名、临时口令、AP 实际地址和获配 IP（原文 L194,198,221,242） | [firmware/provision_service.h:8-17](../firmware/provision_service.h#L8-L17)<br>[firmware/provision_service.c:514-542](../firmware/provision_service.c#L514-L542)<br>[firmware/app_monitor.c:404-440](../firmware/app_monitor.c#L404-L440) | 配网 §2、§5；F3 | 未实现 |
| #3 · F06 | 自包含移动页：扫描、刷新、点选、隐藏网络手填、提交、状态轮询；安全插入 DOM（原文 L190,195–196,204,224,243） | [firmware/portal.c:7-30](../firmware/portal.c#L7-L30)<br>[firmware/portal.c:159-196](../firmware/portal.c#L159-L196)<br>[firmware/provision_service.c:472-511](../firmware/provision_service.c#L472-L511) | API:286–291；F2 | 已实现 |
| #3 · F07 | 扫描按 RSSI 降序、去重，5 s 节流，超频有明确错误（原文 L196,224,243） | [firmware/wifi_manager.c:138-167](../firmware/wifi_manager.c#L138-L167)<br>[firmware/portal.h:6-20](../firmware/portal.h#L6-L20)<br>[firmware/portal.c:75-90](../firmware/portal.c#L75-L90)<br>[firmware/provision_service.c:455-490](../firmware/provision_service.c#L455-L490) | 配网 §8；F2 | 部分 |
| #3 · F08 | 限制 SSID、口令字节数及串口保留字符，校验 UTF-8、JSON 字段、请求上限与输出转义（原文 L198,222,224,239,243） | [firmware/config_store.h:7-15](../firmware/config_store.h#L7-L15)<br>[firmware/portal.c:44-73](../firmware/portal.c#L44-L73)<br>[firmware/portal.c:105-180](../firmware/portal.c#L105-L180)<br>[firmware/provision_service.c:340-426](../firmware/provision_service.c#L340-L426) | 配网 §8；F2 | 部分 |
| #3 · F09 | 先完整发送 202 和 job_id 再试连；关联且拿到 IP 后保存，不因云端故障回滚（原文 L198,222,239,254–261） | [firmware/portal.c:235-245](../firmware/portal.c#L235-L245)<br>[firmware/provision_service.c:495-510](../firmware/provision_service.c#L495-L510)<br>[firmware/provisioning.c:106-151](../firmware/provisioning.c#L106-L151)<br>[firmware/provisioning.c:176-191](../firmware/provisioning.c#L176-L191)<br>[firmware/host_test/test_provision.c:227-274](../firmware/host_test/test_provision.c#L227-L274) | API:289–293；F2 | 已实现 |
| #3 · F10 | 分层反馈 WiFi+IP、互联网/DNS、云状态；区分错密、超时、无 IP 及不可达（原文 L222,239,254–261） | [firmware/provisioning.h:31-41](../firmware/provisioning.h#L31-L41)<br>[firmware/provisioning.c:106-134](../firmware/provisioning.c#L106-L134)<br>[firmware/wifi_manager.c:105-124](../firmware/wifi_manager.c#L105-L124)<br>[firmware/wifi_manager.c:187-188](../firmware/wifi_manager.c#L187-L188)<br>[firmware/provision_service.c:514-542](../firmware/provision_service.c#L514-L542) | 配网 §5.1；F2 | 部分 |
| #3 · F11 | AT24C02 为唯一新增持久化介质；分 8 B 页、双槽序号和 CRC，写非活动槽、回读校验，失败留旧配置（原文 L186,198,224,240） | [firmware/wifi_manager.c:12-75](../firmware/wifi_manager.c#L12-L75)<br>[firmware/config_store.c:5-43](../firmware/config_store.c#L5-L43)<br>[firmware/config_store.c:59-92](../firmware/config_store.c#L59-L92)<br>[firmware/host_test/test_provision.c:78-109](../firmware/host_test/test_provision.c#L78-L109) | 配网 §6；F2 | 已实现 |
| #3 · F12 | 存储格式与寿命策略一致，重复配置跳写，掉电恢复有明确提交边界（原文 L222,224,239–240） | [docs/WIFI_PROVISION_DESIGN.md:147-159](../docs/WIFI_PROVISION_DESIGN.md#L147-L159)<br>[firmware/config_store.c:5-6](../firmware/config_store.c#L5-L6)<br>[firmware/config_store.c:66-92](../firmware/config_store.c#L66-L92)<br>[firmware/wifi_manager.c:67-76](../firmware/wifi_manager.c#L67-L76) | 配网 §6；F2 | 部分 |
| #3 · F13 | 配置/联网唯一所有者，MQTT 等待已提交 STA，配网期间避免两个任务争抢切网（原文 L223,238–239） | [firmware/provision_service.c:189-227](../firmware/provision_service.c#L189-L227)<br>[firmware/provision_service.c:249-270](../firmware/provision_service.c#L249-L270)<br>[firmware/iot_mqtt.c:437-469](../firmware/iot_mqtt.c#L437-L469)<br>[firmware/include/app_config.h:31-37](../firmware/include/app_config.h#L31-L37) | 配网 §9；F3 | 部分 |
| #3 · F14 | 进入配网写引导，退出后写控制台 URI；签收精确匹配、清除成功才解锁，保护外来记录和恢复导航（原文 L199,219,235,239） | [firmware/nfc_ndef.c:115-135](../firmware/nfc_ndef.c#L115-L135)<br>[firmware/provision_service.c:72-137](../firmware/provision_service.c#L72-L137)<br>[firmware/provision_service.c:615-636](../firmware/provision_service.c#L615-L636)<br>[firmware/sensor_drv.c:361-380](../firmware/sensor_drv.c#L361-L380)<br>[firmware/app_monitor.c:343-350](../firmware/app_monitor.c#L343-L350) | 配网 §7；F1/F3 | 部分 |
| #3 · F15 | 控制台导航 URI 仅带设备短标识、不带密钥；底层 56 B 物理上限，服务层 ASCII ≤48 字符（原文 L199,205,219,235） | [firmware/nfc_ndef.c:49-68](../firmware/nfc_ndef.c#L49-L68)<br>[firmware/provision_service.c:84-112](../firmware/provision_service.c#L84-L112)<br>[firmware/provision_service.c:170](../firmware/provision_service.c#L170)<br>[firmware/provision_service.c:575-583](../firmware/provision_service.c#L575-L583) | API:295；F1 | 已实现 |
| #3 · F16 | 每设备每会话 AP 口令或授权、会话超时、日志脱敏后方可接入真实凭据（原文 L224,243） | [firmware/provision_service.c:19-30](../firmware/provision_service.c#L19-L30)<br>[firmware/provision_service.c:619-625](../firmware/provision_service.c#L619-L625)<br>[firmware/provisioning.c:168-172](../firmware/provisioning.c#L168-L172)<br>[firmware/wifi_manager.h:6-9](../firmware/wifi_manager.h#L6-L9)<br>[docs/WIFI_PROVISION_DESIGN.md:187-191](../docs/WIFI_PROVISION_DESIGN.md#L187-L191) | 配网 §8；F2/F3 | 部分 |
| #3 · F17 | Android 各版本手动连 AP、DNS/DHCP、自动弹页、扫网影响、AP+STA 共存、错密重试与 KEY1（原文 L202–205,216,221,226,242–245） | [firmware/wifi_manager.h:6-14](../firmware/wifi_manager.h#L6-L14)<br>[firmware/provision_service.c:545-595](../firmware/provision_service.c#L545-L595) | 配网 §10；F3 | 待实板 |
| #3 · F18 | 核实 EEPROM 地址、独占容量、写保护、寿命、断电恢复；核实 NDEF 范围、RF 冲突、签收和导航（原文 L199,205,219,222,224,239–240） | [firmware/wifi_manager.c:12-55](../firmware/wifi_manager.c#L12-L55)<br>[firmware/provision_service.c:72-137](../firmware/provision_service.c#L72-L137)<br>[firmware/host_test/test_provision.c:78-109](../firmware/host_test/test_provision.c#L78-L109) | 配网 §6–7；F3 | 待实板 |
| #4 · G01 | 移动单页：歌单音量、灯/风扇、蜂鸣测试/消音、温湿度卡片与租约；不虚构风扇档位/转速（原文 L275–285,298,333–335） | [web/index.html:372-403](../web/index.html#L372-L403)<br>[web/index.html:458-474](../web/index.html#L458-L474)<br>[web/index.html:553-647](../web/index.html#L553-L647)<br>[web/index.html:686-689](../web/index.html#L686-L689)<br>[web/index.html:862-870](../web/index.html#L862-L870) | 控制台 §8；G3 | 已实现 |
| #4 · G02 | NFC 终点 GET /console 保留 ?d=，返回单页，不用链接授予控制权（待合流联调）（原文 L275,300,318,338） | [server/main.py:538-550](../server/main.py#L538-L550)<br>[server/tests/test_console_api.py:86-92](../server/tests/test_console_api.py#L86-L92) | API:295；F3/G4 | 已实现 |
| #4 · G03 | 使用 Alink property set/post，不另建示例主题；扩展物模型、SetDeviceProperty、AMQP 接收、模拟器（原文 L291–293,297,310,331,348） | [cloud/thing_model.json:206-461](../cloud/thing_model.json#L206-L461)<br>[cloud/thing_model.json:644-776](../cloud/thing_model.json#L644-L776)<br>[cloud/thing_model.json:859-962](../cloud/thing_model.json#L859-L962)<br>[cloud/thing_model.json:1179-1398](../cloud/thing_model.json#L1179-L1398)<br>[server/aliyun_iot.py:43-62](../server/aliyun_iot.py#L43-L62)<br>[server/aliyun_iot.py:726-736](../server/aliyun_iot.py#L726-L736)<br>[server/main.py:452-472](../server/main.py#L452-L472) | API:58–93；G1 | 已实现 |
| #4 · G04 | 兼容旧五键；cmd_lock_state 仅 0/2，tilt_max 5..90；上下限联动，拒绝无动作、空播放 ID（原文 L310,331,348,353） | [cloud/thing_model.json:131-203](../cloud/thing_model.json#L131-L203)<br>[server/main.py:218-284](../server/main.py#L218-L284)<br>[server/simulator.py:124-150](../server/simulator.py#L124-L150)<br>[firmware/device_ctrl.c:97-105](../firmware/device_ctrl.c#L97-L105)<br>[firmware/cmd_meta.c:132-152](../firmware/cmd_meta.c#L132-L152)<br>[web/index.html:1706-1733](../web/index.html#L1706-L1733) | API:60–74、194–198；G1 | 已实现 |
| #4 · G05 | 区分平台 set 信封 ID、应用 cmd_id、HTTP request_id 与目标设备；服务端补元数据，管道按应用 ID 归并设备回执（原文 L311,333,348–350） | [server/main.py:218-229](../server/main.py#L218-L229)<br>[server/main.py:448-482](../server/main.py#L448-L482)<br>[server/pipeline.py:201-222](../server/pipeline.py#L201-L222)<br>[firmware/cmd_meta.h:65-99](../firmware/cmd_meta.h#L65-L99)<br>[firmware/iot_mqtt.c:265-286](../firmware/iot_mqtt.c#L265-L286) | API:94–98、237–241；G1/G3 | 已实现 |
| #4 · G06 | 区分云 pending/failed、受理、设备终态与物理测量；迟到 pending/duplicate 不覆盖结果，状态和回执走 WS（原文 L311,315,333,349,351） | [server/main.py:466-480](../server/main.py#L466-L480)<br>[server/main.py:504-520](../server/main.py#L504-L520)<br>[server/pipeline.py:255-270](../server/pipeline.py#L255-L270)<br>[web/index.html:640-665](../web/index.html#L640-L665)<br>[web/index.html:1042-1081](../web/index.html#L1042-L1081)<br>[web/index.html:1104-1130](../web/index.html#L1104-L1130) | API:94–98、241–257；G3 | 已实现 |
| #4 · G07 | 核心提供接收后单调毫秒 TTL、回绕比较与 8 ID/30 s 去重；模拟器校验旧版本、重复及过期（原文 L311,317,333,335,350–351） | [firmware/cmd_meta.h:11-16](../firmware/cmd_meta.h#L11-L16)<br>[firmware/cmd_meta.c:64-117](../firmware/cmd_meta.c#L64-L117)<br>[firmware/host_test/test_console.c:145-195](../firmware/host_test/test_console.c#L145-L195)<br>[server/simulator.py:85](../server/simulator.py#L85)<br>[server/simulator.py:120-144](../server/simulator.py#L120-L144) | API:100–104；G2 | 已实现 |
| #4 · G08 | 按 boot_id 与 state_version 刷新快照；断线禁发，不重放，重启清旧租约和未决状态（原文 L311,333,350–351） | [web/index.html:1253-1310](../web/index.html#L1253-L1310)<br>[web/index.html:1650-1666](../web/index.html#L1650-L1666)<br>[server/main.py:504-520](../server/main.py#L504-L520)<br>[firmware/device_ctrl.c:23-34](../firmware/device_ctrl.c#L23-L34)<br>[firmware/device_ctrl.c:133-140](../firmware/device_ctrl.c#L133-L140) | 控制台 §4.3、§5.4–5；G2 | 部分 |
| #4 · G09 | 仲裁：报警优先于人工，人工优先于默认，灯/风扇共享 60 s 租约，报警取消后不复活（原文 L309,311,329,333,349,351） | [firmware/device_ctrl.h:11-38](../firmware/device_ctrl.h#L11-L38)<br>[firmware/device_ctrl.c:36-95](../firmware/device_ctrl.c#L36-L95)<br>[firmware/host_test/test_console.c:196-265](../firmware/host_test/test_console.c#L196-L265)<br>[server/simulator.py:169-176](../server/simulator.py#L169-L176) | 控制台 §3；G2/G5 | 已实现 |
| #4 · G10 | 模拟器和核心用例：原 ID timeout 是租约事件而非第二终态；自然 (4,0)，报警抢占 (4,5)，报警中新请求 (2,5)，输出与版本更新（原文 L309,311,329,349–351） | [firmware/cmd_meta.h:20-39](../firmware/cmd_meta.h#L20-L39)<br>[firmware/host_test/test_console.c:295-360](../firmware/host_test/test_console.c#L295-L360)<br>[server/simulator.py:139-145](../server/simulator.py#L139-L145)<br>[server/simulator.py:195-224](../server/simulator.py#L195-L224)<br>[server/tests/test_console_api.py:190-207](../server/tests/test_console_api.py#L190-L207) | API:91–108、176–192；G3/G5 | 已实现 |
| #4 · G11 | 数据库保存最新命令，审计保留 applied 和 timeout；按 ID 查最新，未找到 404；重复不覆盖（原文 L311,318,333,338,349） | [server/db.py:197-244](../server/db.py#L197-L244)<br>[server/pipeline.py:201-222](../server/pipeline.py#L201-L222)<br>[server/main.py:338-349](../server/main.py#L338-L349)<br>[web/index.html:1104-1130](../web/index.html#L1104-L1130) | API:241、253–257；G3/G4 | 已实现 |
| #4 · G12 | 真实设备 MQTT 回调只投递、拒 retained/超长输入，执行前校验 TTL/版本/去重；每次接收恰一个终态，回执含原 ID 及真实输出（原文 L293,297,310–311,317,331–335,348–351） | [firmware/iot_mqtt.c:186-289](../firmware/iot_mqtt.c#L186-L289)<br>[firmware/iot_mqtt.c:383-425](../firmware/iot_mqtt.c#L383-L425)<br>[firmware/cmd_meta.c:155-167](../firmware/cmd_meta.c#L155-L167)<br>[firmware/device_ctrl.h:34-46](../firmware/device_ctrl.h#L34-L46)<br>[firmware/BUILD.gn:8-16](../firmware/BUILD.gn#L8-L16) | API:91–108；G2/G3/G5 | 部分 |
| #4 · G13 | PF9 暖白、PF8/TIM13 4 kHz 提示/消音，维持原报警波形；人工写入须经监测仲裁并确认成功（原文 L281–283,296,309,329,334） | [firmware/include/app_config.h:100-108](../firmware/include/app_config.h#L100-L108)<br>[firmware/sensor_drv.c:386-458](../firmware/sensor_drv.c#L386-L458)<br>[firmware/app_monitor.c:292-303](../firmware/app_monitor.c#L292-L303)<br>[firmware/app_monitor.c:447-472](../firmware/app_monitor.c#L447-L472)<br>[firmware/device_ctrl.c:36-95](../firmware/device_ctrl.c#L36-L95) | 控制台 §3；G5 | 部分 |
| #4 · G14 | PA8 MOS 风扇安全开关及默认关断，先核负载、电压/电流、保护和复用；不得 MCU 直驱（原文 L282,296,314,334） | [docs/CONSOLE_DESIGN.md:37-44](../docs/CONSOLE_DESIGN.md#L37-L44)<br>[firmware/device_ctrl.c:92-95](../firmware/device_ctrl.c#L92-L95)<br>[firmware/sensor_drv.c:438-468](../firmware/sensor_drv.c#L438-L468)<br>[firmware/include/app_config.h:106-115](../firmware/include/app_config.h#L106-L115) | 控制台 §3；G5 | 部分 |
| #4 · G15 | 复用 SHT31 采样；WS 纯状态不刷新测量时间，网页按最后有效值 5 s 超时提示离线（原文 L285,293,315,335） | [firmware/app_monitor.c:305-320](../firmware/app_monitor.c#L305-L320)<br>[server/pipeline.py:225-260](../server/pipeline.py#L225-L260)<br>[server/tests/test_console_api.py:277-285](../server/tests/test_console_api.py#L277-L285)<br>[web/index.html:812-813](../web/index.html#L812-L813)<br>[web/index.html:897-903](../web/index.html#L897-L903)<br>[web/index.html:1253-1268](../web/index.html#L1253-L1268) | 控制台 §8；API:249；G3 | 部分 |
| #4 · G16 | 仅确认执行后触发灯绳、跑按风扇、音乐或蜂鸣提示；拒绝/超时不播成功，报警可打断（原文 L287–289,299,316,337） | [web/index.html:1085-1102](../web/index.html#L1085-L1102)<br>[firmware/avatar.c:110-144](../firmware/avatar.c#L110-L144)<br>[firmware/display.c:63-86](../firmware/display.c#L63-L86)<br>[firmware/app_monitor.c:404-440](../firmware/app_monitor.c#L404-L440) | 显示 §4；控制台 §8；D2/G3 | 部分 |
| #4 · G17 | 最小访问控制：操作与取流须校验请求头，未配置只限本机；同 IP 默认 60 次/10 s、超限 429 并审计（原文 L318,338） | [server/main.py:103-111](../server/main.py#L103-L111)<br>[server/main.py:364-407](../server/main.py#L364-L407)<br>[server/tests/test_console_api.py:345-396](../server/tests/test_console_api.py#L345-L396)<br>[web/index.html:1311-1342](../web/index.html#L1311-L1342) | API:251–257；G4 | 已实现 |
| #4 · G18 | 用户登录和逐设备授权，区分身份、设备归属与导航（原文 L318,338） | [server/main.py:374-408](../server/main.py#L374-L408)<br>[server/main.py:448-457](../server/main.py#L448-L457)<br>[docs/CONSOLE_DESIGN.md:185-189](../docs/CONSOLE_DESIGN.md#L185-L189) | 控制台 §7；超出 G4 最小令牌 | 未实现 |
| #4 · G19 | 契约及示例覆盖成功、重复、过期、重连、重启、报警期间拒绝与抢占、音乐预取、自然到期（原文 L348–353） | [docs/API_CONTRACT.md:110-198](../docs/API_CONTRACT.md#L110-L198)<br>[docs/CONSOLE_DESIGN.md:104-157](../docs/CONSOLE_DESIGN.md#L104-L157) | API:110–198；G1–G5 | 已实现 |
| #4 · G20 | 真实阿里云物模型、主题权限/负载、MQTT 与 WiFi 共存；PF9/PA8/PF8 实际波形，手机 NFC→点歌、控制、读数、OLED 并发（原文 L296–300,310,314,320,340） | [firmware/iot_mqtt.c:58-70](../firmware/iot_mqtt.c#L58-L70)<br>[firmware/include/app_config.h:100-115](../firmware/include/app_config.h#L100-L115)<br>[server/main.py:452-472](../server/main.py#L452-L472)<br>[web/index.html:553-649](../web/index.html#L553-L649) | 控制台 §9；D3/E4/F3/G5 | 待实板 |

### 未覆盖或仅部分覆盖

以下按当前证据列差异，不把后续计划记为已完成。

- **D04（部分）** 眨眼间隔固定，不是随机；感叹号仅入场位移，无周期闪烁，未见独立挤压回弹。
- **D08（部分）** 合成器已提供；监测仍走旧文本直写，未见业务 tick 与新显示源编入整机。
- **E02（部分）** 原生匹配规格的 WAV 可流式读取；转码支路 subprocess.run 先收完整 PCM，非 ffmpeg 边转边发，曲库只枚举 WAV。
- **E12（部分）** 已有同一播放器与任务；本地 clip 和网络块仍为两份解码逻辑，未统一到公共解码核心。
- **E15（部分）** 当前未接入启动及 GN；断线停止后需重新下发。设备按约定在 NEXT 缺 ID 时重播当前曲目，网页只传动作，模拟器则轮换；建议网页按歌单同时传下一首 cmd_track_id，或由服务端补齐。
- **F03（部分）** 提供 start/stop，空配置 boot_connect 返回失败；未见首次自动调用、KEY1 独立手势或会话超时后自动重进。
- **F05（未实现）** 服务有状态快照，但监测画面没有配网界面。
- **F07（部分）** 按 RSSI 排序、去重与 5 s 缓存已做；超频回缓存，未见设计中的 429/错误 7 返回路径。
- **F08（部分）** 长度和编码边界已设；未按网络认证类型区分可留空与应拒绝的口令。
- **F10（部分）** 三字段分开，但互联网探测固定返回未知，映射为 false；适配未区分全部错误，未比对目标 SSID 与新租约。
- **F12（部分）** 设计为 2×128 B、独立提交页；实现为 2×112 B、首部最后写，未见相同配置跳写。须固定互通格式。
- **F13（部分）** 服务可提供已提交配置，原 MQTT 仍按编译宏直接连接，未见切网互斥接线。
- **F14（部分）** 服务有写入与恢复钩子，旧签收仍走原始字节匹配；未见四页写入接口定义、业务互斥与清除失败阻止解锁。
- **F16（部分）** 编译期口令、默认空，只有空闲超时；未见会话随机口令、硬超时及 BSP 脱敏闭环，禁止用真实凭据试验。
- **G08（部分）** 网页重建版本和租约，未见换启动后将所有旧未决命令明确标为结果未知；真实设备 boot_id 与重连还依赖集成。
- **G12（部分）** 纯 C 核心和模拟器就绪；当前 MQTT 仍处理原五键、截断长载荷，只见 set_reply 和旧遥测，未见扩展执行队列、原 ID 终态和租约事件发布。
- **G13（部分）** 保留声光驱动和原状态机，未见新仲裁输出进入监测循环与驱动成功确认。
- **G14（部分）** 仅有候选映射、控制核心和模拟；未见 PA8 实机驱动接线。硬件放行前应禁用，不承诺档位。
- **G15（部分）** 服务端与网页能分离时间；板端采集失败沿用旧读数，仍需确保旧值不随周期上报伪装成新测量。
- **G16（部分）** 网页提示按 applied 触发；固件灯与风扇只是图标，未见完整拉绳/跑按动作和执行成功事件接入。
- **G18（未实现）** 现阶段只提供共享令牌和单设备配置，生产登录及逐设备授权已明确延期。

### 必须在实板或真实环境验证（UNTESTED）

- **D09** 实屏列偏移 00/01/02、残影、帧率及 GPIO/CPU 成本；音频与 MQTT 并发时不拖慢采样。在获准的 NOH-MI 上测；20–30 FPS 是目标，不是结论。
- **E13** 确认外扩 SRAM、FMC 初始化/地址和余量，测 UART3 115200 基线及 MQTT 并发吞吐、重传、抖动、水位。64 KiB 环、230400/460800 及 16 kHz 编码是测后选项，不能由 SFTP 推定可行。
- **E14** 测试 J9 清晰出声、音量、停播、切换、报警/签收抢占、断网重连、并发遥测及 OLED，不改受保护引脚。须在获准硬件和真实网络上分阶段观测。
- **F17** Android 各版本手动连 AP、DNS/DHCP、自动弹页、扫网影响、AP+STA 共存、错密重试与 KEY1。自动弹窗/短 URI 唤起属增强；验证无处理应用时的手动入口。
- **F18** 核实 EEPROM 地址、独占容量、写保护、寿命、断电恢复；核实 NDEF 范围、RF 冲突、签收和导航。核实 AP MAC 短标识可用性（缺失时回退到启动时间，并非稳定身份）。I²C 真写先授权；用假数据验证掉电、无旧配置和断云。
- **G20** 真实阿里云物模型、主题权限/负载、MQTT 与 WiFi 共存；PF9/PA8/PF8 实际波形，手机 NFC→点歌、控制、读数、OLED 并发。检查失联、重启、并发告警、消音和抢占的同 ID 回执；模拟成功不能代替实机。

### 修订与验证口径

- #1 厂商并非只有文本接口；#2 clip 起始清零不等于分块协议，256 样本时 (16 + 128) × 8 × 8000 / 256 = 36000 bit/s，不含 HTTP 开销。默认按 63 块预缓冲，即 9072 B、2.016 s。
- #3 不按原 AT/WSC 假设交付。配网成功按关联取得 IP 判定，独立记录互联网与云端状态；禁止把云故障判为密码错误。#4 不另建示例 MQTT 主题；平台接收不等于执行，执行也不等于物理反馈。
- 原文 L84–88、172、263–266、353 提议回填 Issue 正文；本次只有只读授权，未对外修改。可选的全屏表情、16 kHz 编码、MP3 解码、PWM 亮度及风扇档位不作为本轮必交项。
- 按验收清单“主机测试与远端编译验证”，编译与编译型自测仅在 opi。合流后复核 GN 源清单、启动与任务接线、四组主机测试和 ARM 整机链接，再在获准的设备上留存脱敏证据。此处未执行构建、联网实测或硬件操作。

> 后续校准：上文保留原始提案及评论，不作为现行安全或带宽承诺。见 [Issue 正文更新草案](issue-updates.md) 与[验证状态](verification-status.md)。
