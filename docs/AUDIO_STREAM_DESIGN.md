# Issue #2：Wi-Fi 流式点歌与音频仲裁设计

> 以 `protocol/audio/ima_block_v1.md` 为线格式基准。块编解码、压缩环、上采样、仲裁、HTTP 解析与服务端代码已有独立实现；不据此判定板端已能播放。实板出声、吞吐、DMA 时序及真实 socket 均 **UNTESTED**。 **仅限隔离实验**，见[安全边界](#音频与控制台安全边界)。

## 1. 目标与审查决定

设备不预存曲库，只保留原有提示音。仅用 ESP-12F（USART3）经 Wi-Fi 拉取压缩音频，不走 RJ45。监测、报警和遥测优先。

| 审查 | 结论 | 设计落实 |
|---|---|---|
| 第一轮：硬件与播放器 | 复用现有 WM8978/I²S2 DMA 路径，不另起播放器 | §2、§5 单一音频所有者 |
| 第一轮：网络可行性 | 不假设 AT 透传或单边提速；先量共享链路 | §6、§8 |
| 第一轮：内存 | 外扩未核实，不以标称容量承诺缓存 | §4 调用者提供存储 |
| 第二轮：互操作 | 明确块头状态不输出、样本数、尾块和恢复边界 | §3 冻结表与参考向量 |
| 第二轮：异常与抢占 | 限制缓存、分离网络和回填、提示优先；验证断线及并发 | §4–§8 状态迁移与断言 |

## 2. 源码基线与接入点

下表相对 `firmware/`。流式核心是可独立调用的 C 模块；硬件播放仍需区分现有提示音调用和音乐数据接入。

| 位置 | 核对结果与改造边界 |
|---|---|
| `voice_drv.c:32–57,102–179` | 提示音的 `ima_decode_nibble` 使用 IMA 表和 32 位中间值；`ima_init_ctx` 每段归零。流式解码器使用独立的等价表 |
| `voice_drv.c:181–242` | `play_clip_blocking` 先取 DMA 1/2 并预填，清状态后启动，按发送状态取 0 回填，正常播完以两个静音缓冲收尾 |
| `voice_drv.c:244–334` | `music_step` 按 OFF / HOLD / READY 停止、暂停或播放；新流预填双缓冲后启动，回填失败则停止并通知服务层 |
| `voice_drv.c:336–391` | `voice_task` 独占初始化、音量、播放、停止与关闭；先报警再普通提示，均抢占音乐。设置硬件音量时释放锁，之后重新检查命令 |
| `voice_drv.c:393–501` | `voice_drv_init` 建锁、建任务并有界等待就绪；`voice_drv_deinit` 发停止意图并等待退出，不在调用者线程直接关闭播放器 |
| `voice_drv.h:19–60` | 六段提示 ID、`voice_drv_play` 及音量接口；`voice_music_ops_t` 包含 `prompt`、`mode`、`fill`、`started`、`ended` 五个回调 |
| `stubs/audio.h:14–16,18–23,25–32` | `I2S_TX_DMA_BUF_SIZE=8192`、`AUDIO_RET_OK=0`；实际函数原型见下 |
| `app_main.c:22–50,74–83` | 保持启动播报、停机顺序和 `ColdChainVoiceCmd` 轮播入口 |
| `app_monitor.c:202–244,361–385` | 布防、解锁、温度/倾倒/撞击及报警升级触发提示；不在监测线程解码 |
| `include/app_config.h:27–37,42–51` | ESP-12F 接 PB10/PB11；50 ms 节拍、500 ms 采样、2 s 上报、提示音量默认 80 |

```c
int AudioInit(void);
int AudioSPKvolSet(int val);
int AudioPlayerOpen(void);
int AudioPlayerStart(void);
int AudioPlayerPause(void);
uint8_t *AudioPlayerGetDmaAddr(int val);
int AudioPlayerGetSendStatus(void);
void AudioPlayerSendStatusClear(void);
int AudioPlayerStop(void);
int AudioPlayerClose(void);
```

`voice_drv_bind_music` 在持有共享音频锁时注册或解绑回调；在播放任务内填充 DMA，不从中断、监测线程或 MQTT 回调直接操作。
提示音连续 100 次（约 10 ms/次）、音乐连续 200 次（约 5 ms/次）未见 DMA 完成时停止，标称超时约 1 s。按轮询次数触发，实际超时与调度延迟 **UNTESTED**。
`audio_service.h:11–35` 声明监测 / MQTT 接口；`audio_music_state_t` 对应停止 0、播放 1、暂停 2、预取 3。

```c
int audio_service_init(uint32_t now_ms);
void audio_service_deinit(void);
void audio_service_tick(uint32_t now_ms);
int audio_service_play_prompt(int voice_id);
int audio_service_music_cmd(int cmd, const char *track_id, int volume, uint32_t now_ms);
int audio_service_set_volume(int volume);
int audio_service_music_state(void);
const char *audio_service_track_id(void);
int audio_service_volume(void);
void audio_service_on_prompt_done(void);
```

`audio_service.c:388–423` 初始化仲裁器和压缩环、绑定桥接回调、启动网络线程并设置默认音量。
`audio_service.c:446–460` 的 `audio_service_tick` 用 `voice_drv_try_lock` 非阻塞尝试取锁；锁忙则跳过本次，取锁后更新时间，出错或传输结束且声音数据排空时停止。
`audio_service.c:472–546` 接受 `AUDIO_CMD_STOP`、`AUDIO_CMD_PLAY`、`AUDIO_CMD_PAUSE`、`AUDIO_CMD_NEXT`；本地音量参数 -1 表示不改，设置时仅接受 0..100。
同 ID 且无流错误的暂停曲目可用播放命令恢复；下一首总开新流，未传 ID 时仅在非停止状态沿用当前 ID，并不自动遍历目录。`audio_service_track_id` 返回借用字符串，若要跨命令保留须复制。

## 3. IMA-ADPCM 块线格式 v1（冻结）

HTTP 实体由完整块连续拼接，无文件头或额外对齐。固定头 16 字节，整数小端，按偏移读写，不强转未对齐结构体。

| 偏移 | 字节 | 字段 | 类型、含义及校验 |
|---:|---:|---|---|
| 0 | 2 | magic | ASCII `AD`，`0x41 0x44` |
| 2 | 1 | version | uint8，固定 1 |
| 3 | 1 | flags | uint8，bit0=last 尾块，bit1=1 low-nibble-first，其余为零；仅 `0x02/0x03` |
| 4 | 2 | seq | uint16，从 0 逐块加 1，65535 后回绕 0，不重置状态 |
| 6 | 2 | sample_rate | uint16，固定 8000 Hz，单声道 |
| 8 | 2 | block_samples | uint16，N=1..1024，有效 nibble 数=输出 PCM16 样本数 |
| 10 | 2 | initial_predictor | int16，首个码之前的预测值，**不单独输出** |
| 12 | 1 | initial_step_index | uint8，0..88 |
| 13 | 1 | reserved | uint8，固定 0 |
| 14 | 2 | payload_len | uint16，整数除法 `(N+1)//2`，1..512 |
| 16 | payload_len | payload | 每字节先低 nibble 后高；奇数样本最后高 nibble 填 0，不更新状态 |

### 3.1 状态和计量

1. 新流首块状态 0/0。编码端后续块头承接上一块最后一码的重建状态，不用原 PCM 末值，不重复输入边界样本。
2. 解码端每块从头加载状态，块内持续更新，块尾不跨块继承。第一个低 nibble 解出的值才是首样本。
3. 步长 s 取当前索引；差值从 `s>>3` 起，按位 4、2、1 分别加 s、`s>>1`、`s>>2`，各自取整；位 8 决定减或加。
4. 32 位运算后预测值限至 -32768..32767，输出该值；索引按低三位查 `[-1,-1,-1,-1,2,4,6,8]` 并限至 0..88。
5. 总样本数 = Σ block_samples。最后一块即使整长也置 last，不追加空块。4096 样本 @8 kHz = 0.512 s。

标称 256 样本：负载 128 B，含 16 B 块头共 144 B/32 ms；纯负载 4000 B/s，含头 **4500 B/s（36 kbit/s）**。未含 HTTP/TCP/串口/Wi-Fi 开销，两者都不是已验证的稳定安全线。
`server/audio_stream.py:264–267,285–290` 的 `bitrate_bps` 按完整标称块动态计算：`round((HEADER_BYTES + (BLOCK_SAMPLES+1)//2) * 8 * SAMPLE_RATE / BLOCK_SAMPLES)`。
这不是负载字节率，也不含 HTTP/TCP 或串口开销；短尾块不改变目录标称值。
`tools/gen_voice_prompts.py:2–8,30–40` 和 `voice_drv.c:141–179` 的 clip 是裸 nibble，16 kHz 提示直接送双声道。
保留原 clip 表、样本数与初始化方式；`ima_init_ctx` 归零仅适用 clip。流式数据不能去头后整串按 clip 解，也不能将头状态当 PCM。

### 3.2 校验职责

`ima_adpcm.h:8–36`：`IMA_BLOCK_HEADER_BYTES=16`、`IMA_SAMPLE_RATE=8000`、`IMA_MAX_BLOCK_SAMPLES=1024`。最大整块 528 B。`ima_block_t` 是解析结果而非线格式内存映像。

```c
int ima_parse_header(const uint8_t *buf, size_t len, ima_block_t *out);
int ima_decode_block(const ima_block_t *blk, int16_t *out, size_t out_cap, size_t *out_samples);
int ima_decode_block_buf(const uint8_t *buf, size_t len, int16_t *out, size_t out_cap, size_t *out_samples);
size_t ima_resync(const uint8_t *buf, size_t len, size_t from);
```

- `ima_adpcm.c:25–77` 逐字段读小端值并检查头和负载长度。仅头完整时可返回 `-IMA_ERR_SHORT_PAYLOAD`，此时 `payload` 为空。
- `ima_adpcm.c:79–132` 的解码函数成功返回 `IMA_OK`，通过 `out_samples` 传回样本数，容量按单声道样本计。奇数填充高位由编码器置零，解码器忽略，不校验该位。
- 序号、首块零状态、last 及尾部多余字节属于流级校验，不由单块解码器负责。`ima_resync` 返回候选头的偏移，找不到返回 len；候选负载可能尚未收齐。
- v1 无校验和。只搜 `AD` 不足以证明边界；严格新流禁止猜测跳号。断线若无可信完整块偏移，按新流重启，不能把传输分片当恢复点。

## 4. 内存预算、预缓冲与流接口

`audio_stream.h:17–51` 定义单所有者 `audio_stream_t`。调用者提供压缩字节环，若生产和消费分属不同任务，必须在外部串行化；模块没有内置锁。

```c
void as_init(audio_stream_t *s, uint8_t *ring, size_t ring_cap, size_t prefill_bytes);
void as_reset(audio_stream_t *s);
void as_start_fresh(audio_stream_t *s);
size_t as_write(audio_stream_t *s, const uint8_t *data, size_t len);
void as_finish(audio_stream_t *s);
void as_pause(audio_stream_t *s);
void as_resume(audio_stream_t *s);
void as_stop(audio_stream_t *s);
int as_pump(audio_stream_t *s, int16_t *out, size_t frames);
as_state_t as_state(const audio_stream_t *s);
int as_eof(const audio_stream_t *s);
size_t as_free_bytes(const audio_stream_t *s);
```

| 分配对象 | 尺寸与边界 |
|---|---|
| 流状态 | `audio_stream_t` 按 64 位主机常见 ABI 布局为 4224 B，含 `stage[2 * IMA_MAX_BLOCK_SAMPLES]` 的 4096 B；不含外置字节环。板端按实际 ABI 复核 |
| 压缩环 | `audio_service.c:17–53` 静态字节数组，`AUDIO_STREAM_RING_BYTES` 默认 16384 B；服务层要求 2 的幂且不小于 528 B，实际 `.bss` 归属待查链接映射 |
| 解码暂存 | `audio_stream.c:184–187` 在栈上暂存最多 512 B payload；插值在 `stage` 内倒序展开，不再申请另一份 PCM 数组 |
| PCM 双缓冲 | `I2S_TX_DMA_BUF_SIZE=8192` 每缓冲 2048 个 16 位立体声帧，16 kHz 下 128 ms；两块共 16384 B，不属于压缩环 |
| 外扩 SRAM | `docs/HARDWARE_CONSTRAINTS.md:50` 和 `board-workspace/specs/board-spec.md:12–13` 未证实焊装、FMC 初始化、地址及容量；64 KB 环方案 **UNTESTED** |

**区分时间目标与字节水位**：`AUDIO_STREAM_PREFILL_MS` 默认 2000 ms，对应 16000 个输入样本、8000 B 纯负载。`AUDIO_STREAM_BLOCK_SAMPLES` 默认 256，向上取 63 块，即 9072 B 含头、2.016 s。
`audio_service.c:43–48,401–410` 计算 `PREFILL_BLOCKS * BLOCK_BYTES`，超过环容量则限制为环容量，值为零则取一个整块。以上宏在服务源码提供回退值，并非要求配置头已定义。
`audio_stream.c:12–19,129–148` 实际比较 `used` 与 `prefill_bytes`，计入块头。直接调 `as_init` 传 0 才回退为 **8000 B 含头**，标称约 1.78 s，不是服务默认水位。
核心在环满、输入结束或已有完整尾块时可提前处理。服务未启动 DMA 时还检查水位、传输结束或尾块已解码；短曲不必凑满两秒。

## 5. 流状态、插值与音频所有权

### 5.1 从输入到 EOF

| 入口或状态 | 实际行为 |
|---|---|
| `as_init` / `as_reset` | 进入 `AS_PREFILL`。重置保留外部环、容量和阈值，清空游标、状态、统计与残留样本；允许从已知块边界以任意首序号恢复 |
| `as_start_fresh` | 重置后设置 `strict=1`。新 HTTP 请求或切歌用此入口；解首块要求 seq/predictor/index 为 0/0/0，否则 `AS_ERR_SEQ` 或 `AS_ERR_INITIAL` |
| `as_write` | 环绕写入实际可容纳的字节并返回数量，满时返回 0，调用者保留未写部分并暂停拉取；不覆盖未消费数据 |
| `AS_PLAYING` | `as_pump` 请求下一块才校验和解码。后续序号递增并按 uint16 回绕；有效音频以外的输出槽预清零 |
| `AS_UNDERRUN` | 缺头或缺负载且仍可收数据时保留残块、计数，余帧静音；下次泵入先回 `AS_PREFILL` 重新判断水位 |
| `AS_PAUSED` | `as_pause` 保存 `before_pause`，不消费音频；`as_resume` 恢复此前状态。写入仍受环容量限制，暂停网络读取由调用方负责 |
| `as_finish` | 最后一次写入后标记 `input_done`，并不立即检查；继续调用 `as_pump` 才能检测截断、空输入或缺尾块 |
| `AS_EOF` | last 块的有效帧全部送出，后续泵入静音；这与 HTTP 完结是两个条件，调用方还要检查传输结束 |
| `AS_ERROR` | `last_err` 保留负错误码；截断为短头/短载荷，缺尾标志为 `AS_ERR_NO_LAST`，last 后多余字节或输入结束后继续写为 `AS_ERR_TRAILING` |
| `AS_STOPPED` | `as_stop` 重置数据后停止，不再收字节。下一首新流仍必须走严格入口 |

`audio_stream.c:150–167,184–237`：严格模式遇错误立即失败；非严格模式可扫后续有效头候选、丢弃坏段、清 `have_seq` 并保留 `last_err`。
这种恢复能力不保证候选是可信边界。按冻结规范，显式恢复须先具备可靠分块依据；当前 HTTP 路由没有块偏移续传约定。

### 5.2 8 kHz 单声道到 16 kHz 立体声

`audio_stream.c:169–182,240–277`：对相邻 a、b 插入 `(a+b)/2`，使用 32 位中间值并向零取整。非尾块暂存末值 `last_pcm`，下一块先输出跨块中点。
只有真正的尾样本再复制一次，避免每块边界重复。每个结果同时写到左右声道。有效 N 个输入样本精确生成 2N 帧：4096 → **8192 帧**，仍为 0.512 s。
调用方提供 `frames*2` 个 PCM16 槽；`as_pump` 返回实际有效帧数，不含填充静音，不能把它当字节数或左右声道样本总数。

### 5.3 提示音 / 报警优先于音乐

`audio_arbiter.h:7–24` 是纯所有权策略，不直接操作硬件。只区分无所有者、提示、音乐，不额外区分普通提示与报警提示的内部优先级。

```c
void aa_init(audio_arbiter_t *a);
int aa_prompt_begin(audio_arbiter_t *a);
int aa_prompt_end(audio_arbiter_t *a);
int aa_music_request(audio_arbiter_t *a, int req);
int aa_music_started(audio_arbiter_t *a);
aa_owner_t aa_owner(const audio_arbiter_t *a);
int aa_music_epoch(const audio_arbiter_t *a);
```

1. `aa_init` 清零。`aa_music_request` 接受 0 停、1 播、2 暂停；每次 0 或 1 都递增 `music_epoch`，包括提示占用期间，暂停不递增。切歌是新播放请求，不直接传 3。
2. `aa_prompt_begin` 接管为 `AA_OWNER_PROMPT`。返回 1 表示刚抢占音乐，调用者须立即停止音乐，设置的 `music_interrupted` 和 `resume_music_pending` 标记待恢复。
3. 提示期间的音乐请求可更新意图但返回 0，不得并行启动。`aa_prompt_end` 仅在仍请求播放且待恢复时返回 1，所有权转为 `AA_OWNER_MUSIC`，**必须重新预缓冲**。
4. 重新就绪后调用 `aa_music_started` 确认恢复并清除中断与待恢复标志；提示仍在播或不再请求播放则返回 0。暂停或停止不自动复播。
5. `aa_owner` 和 `aa_music_epoch` 供调用方检查。策略本身不操作硬件。`audio_service.c:146–220` 在提示结束允许恢复时重新发播放请求，递增 `music_epoch`，恢复流并等待预缓冲。

服务分开管理仲裁代次 `music_epoch` 和传输代次 `net_epoch`。前者在恢复播放请求时也递增；后者仅停止或新开流时递增，防止旧字节和 EOF 进入新会话。
`music_mode` 向 DMA 所有者返回的是 `net_epoch`，不是仲裁代次。普通暂停走 `VOICE_MUSIC_HOLD`，调用 `AudioPlayerPause`，保留两块已预填的 DMA 缓冲及待处理的完成标志。
同一传输恢复且满足水位时，`VOICE_MUSIC_READY` 通过 `AudioPlayerStart` 续播，不覆盖原缓冲。提示抢占则先停止音乐 DMA，提示结束后重新检查预缓冲并启动。

## 6. Wi-Fi 数据面和 HTTP 客户端

`board-workspace/specs/board-spec.md:21`：ESP-12F 接 USART3，TX/RX 为 PB10/PB11。沿用厂商 `esp_device.c`、`esp_usart.c` 的 `5A 4B` 帧协议。
由 `wifi_sta_netif.c` 对接 STM32 lwIP，整机提供 `lwip/sockets.h`，不假设标准 AT 透传。
保持 115200 基线，不单边改波特率。实板吞吐、抖动和重传均为 UNTESTED；须在 MQTT 与遥测并发下实测后再定采样率，变更须重新协商协议。

`stream_client.h:13–47` 使用 `stream_sock_ops_t` 的 connect、send、recv、close 回调，超时策略与真实 lwIP socket 由服务层提供。
`audio_service.c:74–134` 要求 `CONSOLE_BASE_URL` 使用 HTTP 和字面 IPv4，可带端口与路径前缀；不支持 DNS 或 HTTPS。端点不可用不阻止本地提示。
`audio_service.c:224–299` 非阻塞建连，连接后收发超时设为 100 ms。`audio_service.c:302–386` 在独立网络线程拉流，环满或非音乐所有者时暂停，不计作空闲超时。
`HTTP_IDLE_MS` 为 8000 ms。每次最多取 512 B 且不超过环余量；网络 I/O 不持音频锁，提交前复核传输代次。有媒体类型且与 `application/octet-stream` 不符时拒绝数据。

```c
void sc_init(stream_client_t *c, const stream_sock_ops_t *ops, void *ctx);
int sc_begin(stream_client_t *c, const char *host, uint16_t port, const char *path,
             const char *token, uint32_t now_ms);
int sc_poll(stream_client_t *c, uint8_t *out, size_t out_cap, size_t *out_len, uint32_t now_ms);
int sc_is_eof(const stream_client_t *c);
int sc_status(const stream_client_t *c);
void sc_close(stream_client_t *c);
```

`stream_client.c:47–93` 校验可打印无空格字段，host、path、token 分别最多 63、95、39 字节；路径须以 `/` 开头。请求缓冲 256 B，空令牌省略整行。

```http
GET <path> HTTP/1.1
Host: <host>
Connection: close
User-Agent: nlef407
X-Console-Token: <token>

```

Host 包含显式端口，连接端口独立传递。`CONSOLE_TOKEN` 默认空，服务端未配置令牌时仅本机可取流；远端板卡联调须使用隔离实验令牌，不写入 URL 或日志。
`sc_poll` 增量发送与读取，允许短写和 `-SC_ERR_BUSY` 后重试。先消费 `out_len`，即使同轮 `sc_is_eof` 已成立；实体写完再通知 `as_finish`。
`stream_client.c:127–185,283–314` 仅接受 HTTP/1.0 或 1.1 的 200，响应头总量上限 512 B。记录媒体类型，不自动强制核验音频专用响应头。

| 定界方式 | 行为 |
|---|---|
| Content-Length | 精确读满声明字节即可结束，提前关闭报错；拒绝重复长度及与 chunked 冲突 |
| Transfer-Encoding: chunked | 处理十六进制大小、扩展和尾部头；零块及结束空行后完成，分片不等于音频块 |
| Connection: close | 无前两种定界时以正常接收返回 0 为结束，仍需校验音频 last；网络错误不是 EOF |

## 7. 服务端及 Alink 控制面

- `server/audio_stream.py:193–235` 原生分段读取单声道 8 kHz 16-bit PCM WAV；其他支持的输入经 ffmpeg 转 s16le，当前转换捕获整段输出，不是边转边传。
- `server/audio_stream.py:83–125` 用纯 Python 逐块编码并预读一个样本判断 last。`iter_stream_blocks` 输出块；`decode_stream` 检查完整新流，`decode_block` 可独立解块。
- `server/audio_stream.py:264–312` 枚举 `server/media/` 下合规 WAV，按白名单查 ID，不拼接外部输入为文件路径。`GET /api/music/tracks` 返回目录和 `stream_path`。
- `server/main.py` 的 `GET /api/music/stream/{track_id}` 预取首块，缺曲目返回 404，无法供流返回 503；成功为 `application/octet-stream`。
- 成功响应含 `X-Audio-Format: ima-adpcm-block-v1`、`X-Sample-Rate: 8000`、`X-Block-Samples: 256`。后者是标称值，逐块仍以头内 N 为准。
- 按 `docs/API_CONTRACT.md` 的命令元数据和音乐流章节、`docs/CONSOLE_DESIGN.md`：Alink 下发 `cmd_music`（0 停/1 播/2 暂停/3 下一首）、`cmd_track_id`、`cmd_volume`，不承载音频。
- 播放要求曲目 ID。区分 `accepted` 与 `applied`：预缓冲仅表示受理，播放开始才回已应用；流不可用原因 8。`music_state` 是业务枚举，不能直接序列化 `as_state_t`。

## 8. 分阶段验收与证据

参照 `docs/ACCEPTANCE.md` 的 E1–E4 与远端验证章节。下表是源码覆盖与待执行步骤，不将 mock 当作实板结果。

| 阶段 | 依据与检查项 |
|---|---|
| 1 链路压测 | 对比单路 HTTP 和 MQTT 遥测并行的有效 B/s、最长断流、抖动、重传和重连，验证含头余量；真实 socket **UNTESTED** |
| 2 解码一致性 | `firmware/host_test/test_audio.c:110–155` 对照 4 个正例、3 个坏块及变异头；E1 另存三项音频头和唯一尾块，E2 逐样本比较 |
| 3 单路播放 | `host_test/test_audio.c:167–321` 断言环绕、背压、跨块中点、4096→8192、暂停、欠载、恢复、严格校验和截断；实板出声 **UNTESTED** |
| 4 提示抢占 | `host_test/test_audio.c:323–343` 检查重新预缓冲、恢复、切歌代次和提示期间停止或暂停；实际 DMA 时序 **UNTESTED** |
| 5 并发稳定 | `host_test/test_audio.c:449–491` 用 mock 验三种定界、分片、超长头及坏响应；E3 验回执，E4 并开显示与遥测记录采样偏差、帧率、吞吐及掉音 **UNTESTED** |

`tools/gen_ima_vectors.py` 生成 `protocol/audio/vectors/`；按 `protocol/audio/ima_block_v1.md:38–57` 与 `expected_pcm.json` 比较，非与有损编码前 PCM 比较。

| 向量 | 核验 |
|---|---|
| `sine_440_0p5s.bin`、`zero_state_block.bin` | 4096 样本整尾、零状态 |
| `ramp_silence_odd.bin` | 256+45，填充不输出 |
| `state_continue_2blocks.bin` | 连解 263；偏移 144 恢复第二块，非零初态仅输出 7 个样本 |
| `bad_magic.bin`、`bad_payload_len.bin`、`bad_step_index.bin` | 全部拒绝；另构造乱序、回绕、非法 flags 与缺 last |

`firmware/BUILD.gn:7–23` 当前 7 源文件中未列 `ima_adpcm.c`、`audio_stream.c`、`audio_arbiter.c`、`stream_client.c`、`audio_service.c`。整机接入需显式登记，主机 stub 不进固件。
整机编译仅走 `ssh opi '~/ohos-nlef407/build.sh'`，保存构建、符号与 HEX 检查结果及主机各用例退出码，不用编译结论代替实测。

## 9. 风险与未决项

板上音频型号见 `board-workspace/specs/board-spec.md:20`，实物、片内余量、共享 I²C 时延和 Wi-Fi 并发能力 **UNTESTED**。
服务端块偏移恢复能力尚待约定；未提供就重启新流。若吞吐或内存不足则禁用音乐，保留原提示、报警与监测，不靠加大缓存掩盖长期带宽不足。

## 音频与控制台安全边界

> **音频与控制台仅限隔离实验环境原型，不得接入公网或真实业务网络。**
> 板端 `stream_client` 取流仅支持 `http://` + 数值 IPv4，不解析域名、不支持 TLS/HTTPS。服务端 TLS 反代不能让板端支持 HTTPS；`X-Console-Token` 仍通过明文 HTTP 请求头发送。
> 公网部署前须补齐域名解析、安全传输（TLS 或等效保护）、端到端验证，并分离控制台凭证与设备凭证。BSP 厂商驱动明文日志、缺少生产登录/鉴权及逐设备授权均阻断生产部署；解决前不得使用真实凭据。
