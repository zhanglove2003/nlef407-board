# 冷链监测仪 项目契约（所有子任务必须遵守）

> 下文先列原有接口，再列扩展契约。多端新实现以「命令元数据」「上行回执与扩展遥测」「音乐流与 HTTP API 扩展」「设备配网与 NFC」为准，尤其是控制响应、WS 帧和执行结果；原五项控制请求仍兼容。 **仅限隔离实验**，见[安全边界](#音频与控制台安全边界)。

工程根目录：`E:\Aiproject\鸿蒙单片机`（Windows）。已有 `资料/`（厂商资料：驱动、芯片手册、硬件原理图、引脚分配表、OpenHarmony v4.0-release 源码 tar、开发实验教程 PDF）——只读，不要修改。

## 目录与写入范围（各自只写自己的目录，禁止跨目录写）
| 目录 | 归属 |
|---|---|
| `firmware/` | 设备端固件（C，OpenHarmony LiteOS-M / NOH-MI STM32F407）|
| `server/` | Python FastAPI 后端 |
| `web/` | 单文件前端 `index.html` |
| `cloud/` | 阿里云控制台配置产物（三元组/物模型/AMQP 配置） |
| `docs/` | 文档（谁写谁负责，文件名不冲突） |

## 统一标识
- lock_state：0=ARMED(布防) 1=ALARM(报警) 2=UNLOCKED(已签收解锁)
- alarm_type：0=无 1=温度超限 2=湿度超限 3=倾倒 4=剧烈撞击
- NFC 解锁口令：ASCII 字符串 `UNLOCK:2026`
- 声光行为（设计规范 §4，暖白 LED PF9 / HDF pin 89，不与系统心跳蓝灯 pin 90 冲突）：
  - `ARMED(0)`：暖白 LED 熄灭（表示锁定）、蜂鸣器静音
  - `ALARM(1)`：暖白 LED 快闪（**500ms 完整周期**，250ms 亮 / 250ms 灭）+ 4kHz 蜂鸣器间歇鸣叫（250ms 响 / 250ms 停；`cmd_buzzer=0` 静音）
  - `UNLOCKED(2)`：暖白 LED 常亮（表示已解锁）+ 短鸣两声（响 100ms / 停 100ms ×2）后静音

## 阿里云物模型属性（标识符必须逐字一致）
上报属性（thing.event.property.post）：
`temp_raw`(double,℃) `temp_filtered`(double,℃) `humidity`(double,%) `tilt_angle`(double,°) `accel_g`(double,g) `lock_state`(int) `alarm_type`(int) `buzzer_on`(int)

下发属性（thing.service.property.set）：
`cmd_lock_state`(int, 0=重新布防 2=远程解锁) `cmd_buzzer`(int, 0=消音 1=测试鸣叫) `temp_max`(double) `temp_min`(double) `tilt_max`(double)

云平台默认阈值：temp_min=2.0, temp_max=30.0, tilt_max=35.0；有效下发范围：`temp_min` / `temp_max` ∈ `[-40, 125]` ℃（且 `temp_min < temp_max`），`tilt_max` ∈ `[5, 90]` °；湿度 `humidity` 采用 N=5 滑动平均滤波显示，阈值暂预留（固件默认 0–100%，不触发 `alarm_type=2`）。撞击阈值 accel_g>2.2 或 <0.3；倾角防误报需连续 3 次采样越界（采样周期 500ms）；滤波窗口 N=5 滑动平均。

## 后端 HTTP/WS 契约（前端与后端严格按此实现，字段名逐字一致）
- `GET /api/health` → `{ok:bool, amqp_connected:bool, db_rows:int, last_ts:str|null, simulator:bool}`
- `GET /api/history?limit=50` → `{items:[TelemetryRow], count:int}`，按时间升序返回最近 limit 条（旧→新）
- `GET /api/alarms?limit=100` → `{items:[AlarmRow]}`，按时间倒序（新→旧）
- `POST /api/control` 请求体（字段均可选）：`{cmd_lock_state?:0|2, cmd_buzzer?:0|1, temp_max?:number, temp_min?:number, tilt_max?:number}`
  → `{ok:bool, sent:{...}, cloud:any, error?:str}`；至少有一个字段才算有效请求，非法值返回 400。
- `WS /ws/realtime`：连接建立后服务端只推 JSON 文本帧，形如 `{type, data}`，前端必须忽略未知 type：
  - `{"type":"telemetry","data":TelemetryRow}`
  - `{"type":"alarm","data":AlarmRow}`
  - `{"type":"snapshot","data":{"telemetry":TelemetryRow\|null,"alarms":[AlarmRow]}}` 连接后立即推一次
- 后端直接托管前端静态文件：`GET /` 返回 `web/index.html`（按相对路径 ../web 定位，可配置）。

### TelemetryRow
```json
{"id":123,"ts":"2026-01-01T12:00:00.000Z","temp_raw":25.4,"temp_filtered":25.2,"humidity":58.6,"tilt_angle":3.5,"accel_g":1.01,"lock_state":0,"alarm_type":0,"buzzer_on":0}
```
`ts` 一律 ISO8601 UTC 字符串（带 Z），设备无时间同步时用服务器接收时间。

### AlarmRow
```json
{"id":7,"ts":"2026-01-01T12:00:05.000Z","kind":"alarm","lock_state":1,"alarm_type":1,"message":"温度超限：32.5℃"}
```
`kind` ∈ `alarm`（报警触发）、`nfc_unlock`（NFC 签收解锁）、`remote_unlock`（远程解锁）、`rearm`（重新布防）、`control`（阈值/蜂鸣器下发）。

## 命令元数据（Alink property set 扩展）

下行主题 `thing/service/property/set`，方法 `thing.service.property.set`。`params` 保留 `cmd_lock_state`（0/2）、`cmd_buzzer`（0/1）、`temp_max`、`temp_min`、`tilt_max`，范围和联动校验见上文「阿里云物模型属性」。新增字段如下：

| 参数 | 类型 | 范围 / 默认 | 说明 |
|---|---|---|---|
| `cmd_id` | string | 1..32 个字符，`[A-Za-z0-9_-]`；仅 HTTP 请求省略时由服务端生成 16 位 hex | Alink 动作必填，关联 HTTP、WS 和设备回执 |
| `cmd_ttl_ms` | int | 1000..60000，默认 10000 | 相对设备接收时刻的有效期，单位 ms |
| `state_version` | int | 0..2147483647，默认 0 | 0 不校验；正值与设备当前版本不等则 `rejected`，`reason=3` |
| `cmd_led` | int | 0/1 | 暖白 LED（PF9）关/开，受人工租约约束 |
| `cmd_fan` | int | 0/1 | 风扇关/开（PA8 高有效 MOS），仅输出状态，无档位、无转速反馈 |
| `manual_timeout_ms` | int | 0..600000，0 或省略取默认 60000 | LED / 风扇人工控制租约，单位 ms |
| `cmd_music` | int | 0=stop，1=play，2=pause，3=next | 音乐控制 |
| `cmd_track_id` | string | 1..32 个字符，`[A-Za-z0-9_.-]` | `cmd_music=1` 时必填 |
| `cmd_volume` | int | 0..100 | 扬声器音量 |

至少包含一个动作字段（原五项之一或 `cmd_led`、`cmd_fan`、`cmd_music`、`cmd_volume`）；仅元数据、租约或曲目 ID 不构成动作。忽略未知键，不因此免除动作校验。`cmd_lock_state=1` 是报警状态而非可下发动作，必须拒绝（`reason=2`）。蜂鸣器、音乐等瞬时动作不得使用 retained 下发或执行 retained 重放；同时用 TTL 和 `cmd_id` 去重防止延迟执行、重复触发。

## 上行回执与扩展遥测（property post）

设备通过 `thing/event/property/post`（`thing.event.property.post`）在 `params` 中上报以下扩展字段。接收端在原 `TelemetryRow` 基础上按同名字段解析。

| 属性 | 类型 | 含义 |
|---|---|---|
| `boot_id` | int | 区分本次启动，重启时变化；非密码学随机数，不用于鉴权 |
| `state_version` | int | 本次启动从 0 开始单调递增；每次 applied 导致状态变更时 +1 |
| `led_state` | int | 0/1，暖白 LED 输出关/开 |
| `fan_state` | int | 0/1，风扇输出关/开 |
| `manual_active` | int | 0/1，人工租约未生效/生效 |
| `music_state` | int | 0=stopped，1=playing，2=paused，3=prefetching |
| `music_track_id` | string | 当前曲目 ID，空串表示无 |
| `music_volume` | int | 0..100 |
| `cmd_id` | string | 回显应用命令 ID；空串表示无回执，此时不解读结果和原因 |
| `cmd_result` | int | 0=accepted，1=applied，2=rejected，3=expired，4=timeout，5=duplicate。仅 1/2/3/5 是命令终态，立即生效的人工命令回 1；5 不覆盖首次结果。4 是沿用原 `cmd_id` 的租约状态事件，不是第二次命令终态 |
| `cmd_reason` | int | 0=none，1=unsupported，2=invalid_value，3=stale_version，4=expired，5=preempted_by_alarm，6=busy，7=no_track，8=stream_unavailable。自然到期为 (结果,原因)=(4,0)，报警抢占已有租约为 (4,5)，报警期间新人工命令被拒为 (2,5) |

### 接收、执行与物理反馈

1. **云端接收**：`thing/service/property/set_reply` 回显平台信封 `id`，它不是 `cmd_id`。200 只表示受理，400 为入口拒绝。缺少 `cmd_id` 的直发 Alink 动作在执行前拒收；可关联外层 `id` 时回 `set_reply.code=400`，不生成虚假执行终态。无法恢复外层 ID 或拒收队列也满时不保证有回复。
2. **板端执行**：以设备 post 中的 `cmd_id` + `cmd_result` + `cmd_reason` 为准。对已受理动作生成一次命令终态（applied / rejected / expired / duplicate）；仅排队、预缓冲等延迟执行先报 `accepted(0)`。入口拒收与执行终态分开，QoS 0 不保证送达。
3. **物理反馈**：这里仅 SHT31 温湿度为实际测量；灯、风扇、蜂鸣器均为输出状态。不能把 pending、applied 或输出置位显示成已经测得发光、转动或发声。

### 去重、时钟与仲裁

- 设备保留最近 8 条 `cmd_id`，去重窗口 30 s。重复投递不再执行，回 `duplicate(5)`；这是对重复投递的响应，不覆盖首次执行的终态。离线命令不重放，重连只上报当前状态和版本。
- TTL 从设备接收时开始，超过 `cmd_ttl_ms` 仍未执行则回 `expired(3)`、`reason=4`，停止执行。TTL 和租约均用 `osKernelGetTickCount()` 毫秒单调时钟；用 32 位无符号差值比较经过时长，允许计数器回绕。设备无可信 RTC，不用绝对时间判定。
- 客户端按 `(boot_id, state_version)` 二元组判新旧：先看是否同一次启动，再比较版本。`boot_id` 变化时丢弃旧基线并重建当前状态；重启归零不是旧帧，不按 `boot_id` 数值大小排序。
- 外设优先级：**报警 > 人工控制 > 默认状态**。报警期间拒绝 LED / 风扇人工命令（`rejected`，`reason=5`），仍允许 `cmd_buzzer=0` 消音。既有报警声光行为不变，改动须单独批准。
- 人工租约从控制生效起计时，到期解除人工控制，按当前优先级恢复默认输出并上报 `timeout(4)`。这是设备主动状态事件，不是新命令。用**原 `cmd_id`**（不派生新 ID），自然到期 `cmd_reason=0`，报警抢占已有租约则 `cmd_reason=5`。两者都回退输出（报警优先），`state_version` 加 1，同时上报 `led_state`、`fan_state`、`manual_active=0` 和新版本。

- 同一 `cmd_id` 可先有 applied 命令终态，再有 timeout 状态事件。服务端更新 `commands.status`（applied → timeout），`audit_log` 保留两条记录；前端按最新状态显示「已超时回默认」，被抢占时同时标明报警原因。

### 时序与 JSON 示例

各例按时间从上到下排列，每行一条完整 JSON 消息。`method` 区分 set 和 post，无 `method` 且含 `code` 的是 ack。post 的信封 `id` 独立，`params` 只列有关属性。

**1. 正常执行**：启动 41、版本 6 时远程解锁。接收后直接 applied，版本变为 7。

```jsonl
{"id":"101","version":"1.0","method":"thing.service.property.set","params":{"cmd_id":"open_1","cmd_ttl_ms":10000,"state_version":6,"cmd_lock_state":2}}
{"id":"101","code":200,"data":{}}
{"id":"201","version":"1.0","method":"thing.event.property.post","params":{"boot_id":41,"state_version":7,"lock_state":2,"led_state":1,"cmd_id":"open_1","cmd_result":1,"cmd_reason":0}}
```

**2. 重复命令**：2 s 后再次投递同一应用命令，平台请求 ID 改变。去重命中，不再解锁或鸣叫，版本不变。

```jsonl
{"id":"102","version":"1.0","method":"thing.service.property.set","params":{"cmd_id":"open_1","cmd_ttl_ms":10000,"state_version":6,"cmd_lock_state":2}}
{"id":"102","code":200,"data":{}}
{"id":"202","version":"1.0","method":"thing.event.property.post","params":{"boot_id":41,"state_version":7,"lock_state":2,"cmd_id":"open_1","cmd_result":5,"cmd_reason":0}}
```

**3. 命令过期**：蜂鸣器测试排队，接收后先 accepted，1001 ms 后仍未执行则 expired，不补响。

```jsonl
{"id":"103","version":"1.0","method":"thing.service.property.set","params":{"cmd_id":"buzz_2","cmd_ttl_ms":1000,"state_version":0,"cmd_buzzer":1}}
{"id":"103","code":200,"data":{}}
{"id":"203","version":"1.0","method":"thing.event.property.post","params":{"boot_id":41,"state_version":7,"buzzer_on":0,"cmd_id":"buzz_2","cmd_result":0,"cmd_reason":0}}
{"id":"204","version":"1.0","method":"thing.event.property.post","params":{"boot_id":41,"state_version":7,"buzzer_on":0,"cmd_id":"buzz_2","cmd_result":3,"cmd_reason":4}}
```

**4. 断线重连**：断线前后各一条遥测。离线期间的点歌请求不下发、不缓存重放；重连上报当前状态与版本，不伪造命令回执。

```jsonl
{"id":"205","version":"1.0","method":"thing.event.property.post","params":{"boot_id":41,"state_version":7,"lock_state":2,"led_state":1,"fan_state":0,"manual_active":0,"music_state":0,"cmd_id":"","cmd_result":0,"cmd_reason":0}}
{"id":"206","version":"1.0","method":"thing.event.property.post","params":{"boot_id":41,"state_version":7,"lock_state":2,"led_state":1,"fan_state":0,"manual_active":0,"music_state":0,"cmd_id":"","cmd_result":0,"cmd_reason":0}}
```

**5. 设备重启**：接上例，启动标识从 41 变为 42，版本归零。携带旧版本 7 的下行到达时拒绝执行。

```jsonl
{"id":"1","version":"1.0","method":"thing.event.property.post","params":{"boot_id":42,"state_version":0,"lock_state":0,"led_state":0,"fan_state":0,"manual_active":0,"cmd_id":"","cmd_result":0,"cmd_reason":0}}
{"id":"104","version":"1.0","method":"thing.service.property.set","params":{"cmd_id":"lamp_3","cmd_ttl_ms":10000,"state_version":7,"cmd_led":1}}
{"id":"104","code":200,"data":{}}
{"id":"2","version":"1.0","method":"thing.event.property.post","params":{"boot_id":42,"state_version":0,"led_state":0,"cmd_id":"lamp_3","cmd_result":2,"cmd_reason":3}}
```

**6. 报警抢占**：设备已报警，人工关灯被拒绝，保持报警闪烁；随后允许消音。

```jsonl
{"id":"3","version":"1.0","method":"thing.event.property.post","params":{"boot_id":42,"state_version":1,"lock_state":1,"alarm_type":1,"led_state":1,"buzzer_on":1,"cmd_id":"","cmd_result":0,"cmd_reason":0}}
{"id":"105","version":"1.0","method":"thing.service.property.set","params":{"cmd_id":"lamp_4","cmd_ttl_ms":10000,"state_version":0,"cmd_led":0}}
{"id":"105","code":200,"data":{}}
{"id":"4","version":"1.0","method":"thing.event.property.post","params":{"boot_id":42,"state_version":1,"lock_state":1,"led_state":1,"cmd_id":"lamp_4","cmd_result":2,"cmd_reason":5}}
{"id":"106","version":"1.0","method":"thing.service.property.set","params":{"cmd_id":"mute_5","cmd_ttl_ms":10000,"state_version":0,"cmd_buzzer":0}}
{"id":"106","code":200,"data":{}}
{"id":"5","version":"1.0","method":"thing.event.property.post","params":{"boot_id":42,"state_version":2,"lock_state":1,"buzzer_on":0,"cmd_id":"mute_5","cmd_result":1,"cmd_reason":0}}
```

**7. 音乐预缓冲**：在非报警状态点播；先 accepted + prefetching，缓冲就绪开始播放才回 applied。

```jsonl
{"id":"107","version":"1.0","method":"thing.service.property.set","params":{"cmd_id":"play_6","cmd_ttl_ms":10000,"state_version":0,"cmd_music":1,"cmd_track_id":"demo_01","cmd_volume":35}}
{"id":"107","code":200,"data":{}}
{"id":"301","version":"1.0","method":"thing.event.property.post","params":{"boot_id":43,"state_version":3,"music_state":3,"music_track_id":"demo_01","cmd_id":"play_6","cmd_result":0,"cmd_reason":0}}
{"id":"302","version":"1.0","method":"thing.event.property.post","params":{"boot_id":43,"state_version":4,"music_state":1,"music_track_id":"demo_01","music_volume":35,"cmd_id":"play_6","cmd_result":1,"cmd_reason":0}}
```

**8. 租约超时**：风扇开启立即 applied，5000 ms 后租约到期，输出恢复默认关闭，沿用原 ID 回 timeout 事件。

```jsonl
{"id":"108","version":"1.0","method":"thing.service.property.set","params":{"cmd_id":"fan_7","cmd_ttl_ms":10000,"state_version":0,"cmd_fan":1,"manual_timeout_ms":5000}}
{"id":"108","code":200,"data":{}}
{"id":"303","version":"1.0","method":"thing.event.property.post","params":{"boot_id":43,"state_version":5,"fan_state":1,"manual_active":1,"cmd_id":"fan_7","cmd_result":1,"cmd_reason":0}}
{"id":"304","version":"1.0","method":"thing.event.property.post","params":{"boot_id":43,"state_version":6,"led_state":0,"fan_state":0,"manual_active":0,"cmd_id":"fan_7","cmd_result":4,"cmd_reason":0}}
```

**9. 报警抢占租约**：人工开风扇后触发温度报警，立即取消租约，原 ID 上报 timeout + preempted_by_alarm。与例 6 的新命令被拒绝区分。

```jsonl
{"id":"109","version":"1.0","method":"thing.service.property.set","params":{"cmd_id":"fan_8","cmd_ttl_ms":10000,"state_version":0,"cmd_fan":1}}
{"id":"109","code":200,"data":{}}
{"id":"305","version":"1.0","method":"thing.event.property.post","params":{"boot_id":43,"state_version":7,"fan_state":1,"manual_active":1,"cmd_id":"fan_8","cmd_result":1,"cmd_reason":0}}
{"id":"306","version":"1.0","method":"thing.event.property.post","params":{"boot_id":43,"state_version":8,"lock_state":1,"alarm_type":1,"led_state":1,"fan_state":0,"manual_active":0,"cmd_id":"fan_8","cmd_result":4,"cmd_reason":5}}
```

### 兼容策略

- 旧固件缺少新键时，服务端和前端将数字按 0、字符串按空串处理。空 `cmd_id` 不是 accepted 或执行成功；无回执时不把平台接收提升为 applied。
- 旧客户端只发原五项中的动作时，服务端自动生成 `cmd_id`，补 `cmd_ttl_ms=10000`、`state_version=0`；无需客户端升级即可发起控制。
- `cloud/thing_model.json` 同步属性、post、set、get。`cmd_id` 和 `state_version` 双向复用；`cmd_lock_state` 枚举仅 0/2，`tilt_max` 限 5..90°。只读测量值 `tilt_angle` 仍为 0..180°，`lock_state` 仍可上报 1。

## 音乐流与 HTTP API 扩展

### 曲目与块流

`GET /api/music/tracks` 返回曲目列表（仅为字段示例，不指向真实文件）：

```json
{"tracks":[{"id":"demo_01","title":"示例曲目","artist":"示例作者","duration_ms":32000,"sample_rate":8000,"block_samples":256,"bitrate_bps":36000,"stream_path":"/api/music/stream/demo_01"}]}
```

`GET /api/music/stream/{track_id}` 成功响应头：

```http
Content-Type: application/octet-stream
X-Audio-Format: ima-adpcm-block-v1
X-Sample-Rate: 8000
X-Block-Samples: 256
```

响应体是连续 IMA-ADPCM 块，HTTP 分片不是块边界。逐块按头内实际样本数解码。标称 256 样本：负载 128 B，含 16 B 块头共 144 B/32 ms；纯负载 4000 B/s，含头 **4500 B/s（36 kbit/s）**。未含 HTTP/TCP/串口/Wi-Fi 开销，两者都不是已验证的稳定安全线。 实板吞吐、抖动和重传均为 UNTESTED；须在 MQTT 与遥测并发下实测后再定采样率，变更须重新协商协议。

| 字节偏移 | 字段 | 类型与约束 |
|---|---|---|
| 0 | magic | 2 字节 `AD`（0x41 0x44） |
| 2 | version | uint8，1 |
| 3 | flags | uint8，bit0=last（尾块），bit1=1（low-nibble-first），其余为 0 |
| 4 | seq | uint16，从 0 逐块递增，65535 后回绕 |
| 6 | sample_rate | uint16，8000 Hz |
| 8 | block_samples | uint16，1..1024 |
| 10 | initial_predictor | int16，起始预测状态，不单独输出样本 |
| 12 | initial_step_index | uint8，0..88 |
| 13 | reserved | uint8，0 |
| 14 | payload_len | uint16，`(block_samples + 1) / 2` 整除取下整 |
| 16 | payload | 低 nibble 先；奇数样本的末字节高 nibble 填 0，解码忽略 |

协议、向量和播放设计见 [块协议](../protocol/audio/ima_block_v1.md) 与 [音频流设计](AUDIO_STREAM_DESIGN.md)。

### 控制、历史与 WS

- `POST /api/control`：在原请求体上增加命令元数据表中的可选字段，仍校验动作和参数。**HTTP 侧拒绝未知键**（`extra="forbid"`），与设备侧 Alink property set 忽略未知键不同。非法参数、未知键或缺少动作时，沿用现有 400 校验响应（含 `ok:false` 与 `detail`）。
- **播放命令分单**：`POST /api/control` 中 `cmd_music=1`（PLAY）不得与 `cmd_led`、`cmd_fan`、`cmd_lock_state`、`cmd_buzzer`、`temp_max`、`temp_min`、`tilt_max` 任一动作同单。播放时必填 `cmd_track_id`，可同单携带 `cmd_volume`、`cmd_id`、`cmd_ttl_ms`、`state_version`、`manual_timeout_ms`。`cmd_music=0/2/3` 与上述七项动作混合时同样拒绝。混合请求整单拒绝，HTTP 沿用现有 400 校验响应；设备或模拟器收到此类命令时回 `rejected(2)` + `reason=2`（invalid_value）。延迟播放会先发 `accepted(0)`，若同单启动人工租约，可能导致 `timeout` 早于 `applied` 到达。
- 控制响应仅追加字段，保留原有 `ok`、`sent`、`cloud` 和可选 `error`。扩展后核心字段为 `{ok, request_id, cmd_id, status, detail}`。`request_id` 标识 HTTP 请求（UUID），与平台 set 信封 `id` 区分；`cmd_id` 关联命令全程。示例：`{"ok":true,"sent":{"cmd_lock_state":2},"cloud":{},"request_id":"12345678-1234-4abc-8def-123456789abc","cmd_id":"open_1","status":"pending","detail":"已接收，等待设备回执"}`。`ok` 不代表设备已执行。
- `GET /api/commands?limit=` 查询最近命令；`GET /api/commands/{cmd_id}` 返回该 ID 的最新命令对象（`cmd_id, request_id, device, payload, status, reason, created_ts, updated_ts`），未知 ID 返回 HTTP 404。`applied`、`timeout` 等多条回执历史保存在 `audit_log`，不由该接口返回。
- `WS /ws/realtime` 的 snapshot 在 `data` 中增加 `commands`（最近命令）和 `music`（当前音乐状态），保留 `telemetry` 和 `alarms`。新增帧分别使用顶层 `cmd` 和 `music`，不包在 `data` 中，`ts` 沿用 UTC 约定：

```jsonl
{"type":"command","cmd":{"cmd_id":"open_1","request_id":"12345678-1234-4abc-8def-123456789abc","status":"applied","result":1,"reason":0,"ts":"2026-01-01T12:00:01.000Z"}}
{"type":"music","music":{"state":1,"track_id":"demo_01","volume":35,"ts":"2026-01-01T12:00:02.000Z"}}
```

**采样时间**：纯回执或纯状态遥测帧不含温湿度等真实测量键，只更新状态快照与命令状态，不写入传感器历史、不刷新有效采样时间。快照中的 `telemetry.ts` 保持最后一次真实采样时间，不使用回执或状态帧的到达时间。

### 鉴权、限流与持久化

设置 `CONSOLE_TOKEN` 后，控制写接口与音乐流接口必须携带有效的 `X-Console-Token` 请求头。`CONSOLE_TOKEN` 未设置或为空时，服务启动时打印告警，这两类接口**仅允许本机来源**（`127.0.0.1`、`::1` 或 `localhost`）；非本机请求返回 HTTP 403 JSON，并写入 `audit_log`。其他只读接口与 WS 不受此限制。

NFC URL、流地址均不得包含长期密钥。内存限流默认每 IP 每 10 s 最多 60 次请求，超限返回 HTTP 429。审计写入 `audit_log`；`commands` 每个 ID 仅存最新状态。

`commands.status` 取值：`pending | accepted | applied | rejected | expired | timeout | duplicate | failed`。`failed` 仅为云端下发失败的非终态标记，`reason` 为 `NULL`，不同于设备拒绝执行的 `rejected`。服务端仅在该命令尚无任何设备回执时才写入 `failed`。设备真实回执（`applied`、`rejected`、`expired`、`timeout`）始终优先：先到的回执不被云端失败覆盖，后到的回执可覆盖 `failed`。`duplicate` 不覆盖原终态；租约事件 `timeout` 可覆盖 `applied`，两条回执分别保留在 `audit_log`。

用 `CREATE TABLE IF NOT EXISTS` 幂等迁移，保留已有数据：

```sql
CREATE TABLE IF NOT EXISTS commands (
  cmd_id TEXT PRIMARY KEY, request_id TEXT, device TEXT, payload TEXT,
  status TEXT, reason INTEGER, created_ts REAL, updated_ts REAL
);
CREATE TABLE IF NOT EXISTS audit_log (
  id INTEGER PRIMARY KEY AUTOINCREMENT, ts REAL, ip TEXT,
  action TEXT, cmd_id TEXT, result TEXT
);
```

| 环境变量 | 用途 / 默认 |
|---|---|
| `CONSOLE_TOKEN` | 控制与流鉴权，未设置时按上述限制处理 |
| `CONSOLE_BASE_URL` | 控制台对外基础 URL，用于构造导航地址 |
| `MEDIA_DIR` | 媒体目录，默认 `server/media` |
| `COMMAND_TTL_MS` | 命令有效期，默认 10000 ms |
| `MANUAL_TIMEOUT_MS` | 人工控制租约，默认 60000 ms |
| `RATE_LIMIT_MAX` | 窗口请求上限，默认 60 |
| `RATE_LIMIT_WINDOW_S` | 限流窗口，默认 10 s |

## 设备配网与 NFC

以下 HTTP 路径属于设备端配网页，与控制台后端的 `GET /` 不同。

| 请求 | 约定 |
|---|---|
| `GET /` | 返回配网页 |
| `GET /scan` | 返回 `{aps:[{ssid,rssi,auth,channel}],scan_ts}` |
| `POST /connect` | 请求 `{ssid,password}`；先返回 HTTP `202` 和 `{"stage":"trial_connect","job_id":"job_1"}`，不表示已经联网 |
| `GET /status` | 轮询 `{stage,wifi_connected,ip,internet_ok,cloud_ok,error_code}`；区分 Wi-Fi、互联网与云连接 |

`error_code`：0=none，1=invalid_input，2=not_found，3=connect_timeout，4=auth_failed，5=no_ip，6=busy，7=rate_limited。

NFC 按 NDEF 记录类型区分：既有签收口令使用文本记录；配网短 URI 为 `nlef407://setup`；控制台短 URI 为 `https://<host>/console?d=<device_id>`（集成目标：ASCII ≤48 字符）。当前 64 字节写入区预留 8 字节给 NDEF 及封装，URI 载荷物理上限 56 字节，控制台仍遵守更严的 48 字符限制。URI 仅导航，不授予控制权限、不触发签收、不携带长期密钥。

## 运行与验证约定
- 后端必须支持 `SIMULATOR=1`（环境变量）或 `python main.py --simulator`：无阿里云凭据时本地模拟设备数据（500ms 一条、周期越界演示），保证前端可离线演示与自测。默认端口 8000，`http://127.0.0.1:8000`。
- 云配置从 `cloud/aliyun_env.json`（或环境变量）读取；该文件缺失时后端不得崩溃，应回退到 simulator 并在 `/api/health` 中体现。

### cloud/aliyun_env.json 字段约定（云端子任务产出，后端读取）
```json
{"productKey":"...","deviceName":"...","deviceSecret":"...","regionId":"cn-shanghai","accessKeyId":"...","accessKeySecret":"...","iotInstanceId":"iot-06z00hqfmjy48dl","uid":"...","amqpHost":"...","amqpPort":5671,"consumerGroupId":"...","clientId":"...","queueName":"..."}
```
缺失字段可为空串；后端需容错。严禁把真实密钥提交进文档/前端/最终答复。

## 音频与控制台安全边界

> **音频与控制台仅限隔离实验环境原型，不得接入公网或真实业务网络。**
> 板端 `stream_client` 取流仅支持 `http://` + 数值 IPv4，不解析域名、不支持 TLS/HTTPS。服务端 TLS 反代不能让板端支持 HTTPS；`X-Console-Token` 仍通过明文 HTTP 请求头发送。
> 公网部署前须补齐域名解析、安全传输（TLS 或等效保护）、端到端验证，并分离控制台凭证与设备凭证。BSP 厂商驱动明文日志、缺少生产登录/鉴权及逐设备授权均阻断生产部署；解决前不得使用真实凭据。
