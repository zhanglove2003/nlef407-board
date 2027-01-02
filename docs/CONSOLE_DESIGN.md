# Issue #4｜移动控制台与设备回执契约

> 设计与实现对照。验证分层见[验证状态矩阵](../board-workspace/verification-status.md)，主机通过不代表实板通过。 **仅限隔离实验**，见[安全边界](#音频与控制台安全边界)。

## 1. 目标与两轮审查

在现有冷链单页增加点歌、灯、风扇、蜂鸣器和 SHT31 卡片。不改变既有报警声光行为，改变须单独批准。

|审查|问题|决定|
|---|---|---|
|第一轮|是否另建主题|复用阿里云 Alink，废弃旧示例 `nlef407/cmd/actuator`、`nlef407/state`，不双发。|
|第一轮|手动控制与报警竞争|单任务仲裁、限时租约、报警抢占，硬件核验后才开放。|
|第一轮|页面成功是否等于设备动作|分云接收、设备回执、物理测量；不虚构转速。|
|第二轮|重复、延迟、重启和乱序|冻结 ID、TTL、双版本、一次终态与独立租约事件（§4–5）。|
|第二轮|接口、权限及联动如何验收|数据库迁移、限流审计、离线模拟、确认后动画（§6–9）。|

## 2. 基线和改造位置

`docs/API_CONTRACT.md:14–42` 定义锁、声光、八上行五下行及 WS；回归 `docs/ACCEPTANCE.md:11–17,31–37,45–52`。

|位置（固件相对 firmware/）|现状与约束|
|---|---|
|`app_main.c:26–41`、`app_monitor.h:11–14,37–53,71–83`|初始化后启动 MQTT，监测任务独占外设；加锁接口受理不等于执行。|
|`app_monitor.c:77–119,121–130,135–186`|状态与互斥、撞击 > 倾倒 > 温度 > 湿度、短鸣序列。|
|`:191–233,275–351`|取出并清空命令槽、处理锁与蜂鸣、采样、NFC；SHT31 失败沿用旧值。|
|`:353–442,447–494`|判警、快照、OLED 差分、声光和上报标志；报警未消音时 buzzer_on 为逻辑 1。|
|`:499–516,521–579,624–645,647–746`|KEY0 长按 2 s 布防、初始化、50 ms 节拍和 500 ms 采样、加锁 API。|
|`iot_mqtt.c:58–60,109–133,186–289`|`/sys/{productKey}/{deviceName}/thing/` 下 `service/property/set`、`service/property/set_reply`、`event/property/post`；回复可因主题过长禁用。|
|`iot_mqtt.c:383–431,471–501`|八属性 QoS0、非 retained，重连即报，变化或每 2 s 上报。|
|`cloud/thing_model.json:9–191,209–375,393–453,470–651`|同步扩展属性和 post/set/get 定义；当前锁范围 0..2 不代表 1 可写。|
|`server/main.py:269–306,312–325`|SetDeviceProperty 或模拟器，成功即记控制；snapshot 仅遥测和报警。|

## 3. 仲裁和硬件约束

**报警 > 人工控制 > 默认状态**。保留锁状态机；不是让人工灯控修改布防状态。

|资源|默认、人工与抢占|
|---|---|
|暖白灯|PF9，HDF 89，高有效。布防灭，签收常亮；报警 250 ms 亮/250 ms 灭。PF10 蓝灯系统心跳不可占。|
|风扇|PA8 高有效开 5 V 风机 MOS，默认和报警回关，仅开关输出，非 PWM，无档位、无转速反馈。|
|蜂鸣器|PF8/TIM13_CH1 4 kHz；测试 300 ms，签收 100 ms 响/停两次，报警 250 ms 响/停。消音不解警。|

依据 `sensor_drv.c:386–468,511–553`、`include/app_config.h:42–50,101–114`、`board-workspace/specs/board-spec.md:14,18–19`。
严禁 GPIO 直驱电机；负载、电压、电流、MOS、感性保护和引脚复用未核 **UNTESTED**，默认禁用风扇并回 unsupported。

1. MQTT 仅投递有界队列，替换易覆盖的单槽；监测任务取出后再检查版本、TTL、报警，锁内只交换数据。
2. 人工灯/风扇共享租约，默认 60 s，新动作更新指定输出并续租，最近一次成功命令持有；到期恢复当前锁状态默认输出。
3. 报警中拒绝人工 LED/风扇（reason=5），仍允许 `cmd_buzzer=0`。已有租约立即中止，解警不复活。
4. 不改原短鸣序列优先逻辑。驱动写失败不能标 applied；`led_warm_set` 现丢弃返回值，需先改成可检查写结果。

## 4. Alink 冻结字段

### 4.1 下行 thing.service.property.set 的 params

|字段|类型与范围|语义|
|---|---|---|
|cmd_id|string 1..32 `[A-Za-z0-9_-]`|Alink 动作必填；仅 HTTP 请求省略时服务端生成 16 位 hex。|
|cmd_ttl_ms|int 1000..60000|默认 10000。|
|state_version|int 0..2147483647|默认 0 不校验；正数不等于当前值则拒绝。|
|cmd_led|int 0/1|关/开。|
|cmd_fan|int 0/1|关/开。|
|manual_timeout_ms|int 0..600000|0 或省略用 60000，仅灯和风扇。|
|cmd_music|int 0..3|0 stop、1 play、2 pause、3 next。|
|cmd_track_id|string 1..32 `[A-Za-z0-9_.-]`|目录内曲目 ID，不是路径。|
|cmd_volume|int 0..100|音量。|
|cmd_lock_state|int 0/2|布防/解锁；1 拒绝 reason=2。|
|cmd_buzzer|int 0/1|消音/测试。|
|temp_max|double -40..125|上限。|
|temp_min|double -40..125|下限，必须小于上限。|
|tilt_max|double 5..90|倾角上限。|

至少一个动作字段；ID、TTL、版本、租时、曲目选择本身不算动作。整体校验，禁止部分非法仍执行；延迟播放与其他外设分单。
`iot_mqtt.c:53–54,135–184,258–263` 的 512 B 缓冲、字符串检索、截断和整包日志需改：严格解析 params，拒绝超长、重复键和类型错误，脱敏。

### 4.2 上行 thing.event.property.post 新增 params

保留 temp_raw、temp_filtered、humidity、tilt_angle、accel_g、lock_state、alarm_type、buzzer_on。

|字段|类型|含义|
|---|---|---|
|boot_id|int|每次启动变化，非密码学随机，不作身份认证。|
|state_version|int|启动归零，每次 applied 状态改变后递增；抢占和到期也递增。|
|led_state|int 0/1|灯输出，报警另标闪烁。|
|fan_state|int 0/1|风扇控制输出。|
|manual_active|int 0/1|人工租约是否生效。|
|music_state|int|0 stopped、1 playing、2 paused、3 prefetching。|
|music_track_id|string|当前曲目，无曲目为空。|
|music_volume|int 0..100|当前音量。|
|cmd_id|string|回显应用 ID。|
|cmd_result|int|0=accepted、1=applied、2=rejected、3=expired、4=timeout、5=duplicate。|
|cmd_reason|int|0=none、1=unsupported、2=invalid_value、3=stale_version、4=expired、5=preempted_by_alarm、6=busy、7=no_track、8=stream_unavailable。|

回执三字段同时出现，普通快照可省略。校验 payload 和 pub.data 两级长度，必要时拆分快照和回执，禁止截断。

### 4.3 时序规则

- 平台信封 `id` 关联 set_reply，200 只到受理。HTTP `request_id` 是独立的请求 UUID。缺少 `cmd_id` 的直发 Alink 动作在执行前拒收；可关联外层 `id` 时回 `set_reply.code=400`，不生成虚假执行终态。无法恢复外层 ID 或拒收队列也满时不保证有回复。
- 已受理的动作以 `cmd_id` 关联一次命令终态（1/2/3/5），排队或预缓冲可先报 accepted；QoS 0 不保证送达，不能把入口拒收或无回执当成功。
- 30 s 环形 8 条去重，执行中另保留；重复投递回 duplicate，不再驱动、不覆盖原终态。禁止 retained 和离线积压，特别是测试鸣叫。
- TTL 从设备收到起算，`osKernelGetTickCount()` 毫秒，`(uint32_t)(now-start) >= ttl` 回绕安全；无可信 RTC，不用绝对时间。到期未执行回 expired。
- TTL 无法识别到达前延迟，必须拒绝 retained、关闭离线重放。客户端比较 `(boot_id, state_version)`，同启动丢弃旧版本，换启动重建快照。
- timeout 是原 cmd_id 的独立租约状态事件，不是第二个命令终态。commands 同行 applied→timeout，历史保留两次，清 manual_active 并递增版本。

## 5. 八组消息样例与展示

每行独立 JSON；首组为完整信封，其余按下行、上行 params 或状态事件顺序展示。

### 5.1 正常：HTTP pending → 设备 applied；风扇仅标“输出已开”
```jsonl
{"ok":true,"sent":{"cmd_fan":1},"cloud":{},"request_id":"12345678-1234-4abc-8def-123456789abc","cmd_id":"fan_7","status":"pending","detail":"queued"}
{"id":"21","version":"1.0","method":"thing.service.property.set","params":{"cmd_id":"fan_7","cmd_fan":1,"cmd_ttl_ms":10000,"state_version":6}}
{"id":"21","code":200,"data":{}}
{"id":"22","version":"1.0","method":"thing.event.property.post","params":{"boot_id":8,"state_version":7,"cmd_id":"fan_7","cmd_result":1,"cmd_reason":0,"fan_state":1,"manual_active":1}}
```

### 5.2 重复：duplicate，保留原结果，不续租
```jsonl
{"cmd_id":"fan_7","cmd_fan":1}
{"cmd_id":"fan_7","cmd_result":5,"cmd_reason":0,"boot_id":8,"state_version":7}
```

### 5.3 队列超过 1 s：pending → expired，不鸣叫
```jsonl
{"cmd_id":"b1","cmd_buzzer":1,"cmd_ttl_ms":1000}
{"cmd_id":"b1","cmd_result":0,"cmd_reason":0}
{"cmd_id":"b1","cmd_result":3,"cmd_reason":4}
```

### 5.4 断线重连：离线禁发，不重放，只恢复当前输出
```jsonl
{"type":"snapshot","data":{"telemetry":{"boot_id":8,"state_version":7,"fan_state":1},"alarms":[],"commands":[],"music":{"state":0,"track_id":"","volume":0,"ts":"2026-01-01T12:00:02.000Z"}}}
```

### 5.5 重启：清旧倒计时，未决命令显示结果未知
```jsonl
{"boot_id":9,"state_version":0,"manual_active":0,"fan_state":0}
```

### 5.6 报警：旧租约中断，新命令 rejected
```jsonl
{"boot_id":8,"state_version":8,"lock_state":1,"cmd_id":"fan_7","cmd_result":4,"cmd_reason":5,"manual_active":0,"fan_state":0}
{"cmd_id":"led1","cmd_led":1}
{"cmd_id":"led1","cmd_result":2,"cmd_reason":5}
```

### 5.7 音乐：accepted 显示缓冲中，applied 才显示播放
```jsonl
{"cmd_id":"m1","cmd_music":1,"cmd_track_id":"demo"}
{"cmd_id":"m1","cmd_result":0,"cmd_reason":0,"music_state":3}
{"cmd_id":"m1","cmd_result":1,"cmd_reason":0,"music_state":1,"boot_id":9,"state_version":1}
```

### 5.8 正常租约结束（与报警分支互斥）：timeout 显示“已超时回默认”
```jsonl
{"boot_id":8,"state_version":8,"cmd_id":"fan_7","cmd_result":4,"cmd_reason":0,"manual_active":0,"fan_state":0}
```

## 6. 服务端与数据

|接口|行为|
|---|---|
|`POST /api/control`|§4.1 字段，HTTP 200 返回 `{ok, request_id, cmd_id, status, detail}`，兼容旧 sent/cloud/error；非法 400。|
|`GET /api/commands?limit=50`|返回 `{"commands":[...]}`，按创建时间倒序，范围 1..500。|
|`GET /api/commands/{cmd_id}`|直接返回该 ID 的最新命令对象，未知 404。历史回执另存审计表。|
|`GET /api/music/tracks`|可用曲目目录。|
|`GET /api/music/stream/{track_id}`|原生 8 kHz 单声道 PCM16 WAV 可直接分块编码；其他支持的输入需 ffmpeg，首块不可用时返回 503。|

`/ws/realtime` 保留 telemetry/alarm，snapshot.data 增加最近 20 条 commands 及 music。新增帧用顶层 cmd 和 music，不套 data，ts 为 ISO 8601 UTC：
```jsonl
{"type":"command","cmd":{"cmd_id":"fan_7","request_id":"12345678-1234-4abc-8def-123456789abc","status":"applied","result":1,"reason":0,"ts":"2026-01-01T12:00:01.000Z"}}
{"type":"music","music":{"state":1,"track_id":"demo","volume":50,"ts":"2026-01-01T12:00:02.000Z"}}
```

按 `docs/API_CONTRACT.md:237–265`、`server/db.py:68–77` 幂等建表，保留旧 telemetry 数据且不增列。以下时间戳为 REAL Unix 秒：
```sql
CREATE TABLE IF NOT EXISTS commands(cmd_id TEXT PRIMARY KEY, request_id TEXT, device TEXT, payload TEXT, status TEXT, reason INTEGER, created_ts REAL, updated_ts REAL);
CREATE TABLE IF NOT EXISTS audit_log(id INTEGER PRIMARY KEY AUTOINCREMENT, ts REAL, ip TEXT, action TEXT, cmd_id TEXT, result TEXT);
```

- 先建 pending 后下发，条件更新防止迟到 HTTP 覆盖回执；commands 仅存最新状态，applied 和 timeout 分别追加到 audit_log。
- `server/aliyun_iot.py:43,392–443,717–727` 扩展 AMQP 键和过滤，兼容 params/items，保留纯回执。
- `server/pipeline.py:151–167,195–247` 分流回执，落库后广播；旧遥测扩展键在快照和 WS 中数字缺省 0、字符串缺省空串。纯回执不记传感器历史，不应刷新有效采样时间。
- `server/simulator.py:66–103,127–153` 模拟新命令、版本、抢占与回执；隔离模拟和真实设备，禁用模拟回执确认真实动作。

## 7. 最小安全边界

`CONSOLE_TOKEN` 非空时，控制写入和取流要求有效 `X-Console-Token`，否则返回 401；令牌未配置时只允许本机访问这两类接口，非本机返回 403。只读接口与 WS 不受该令牌保护。
每 IP 内存限流默认 60 请求/10 s，超限 429。授权失败及控制结果落审计库，不记录令牌。
NFC URL 仅导航；流地址只含 track_id，限定可信 `CONSOLE_BASE_URL`，禁止携带凭据和任意重定向。生产登录、设备授权范围外 **UNTESTED**。

## 8. 移动端单页

`web/index.html:355,395,453,482,551` 保留顶栏、指标、图表、控制日志和连接栏；窄屏单列，大屏分区。
- 音乐区提供歌单、播放/暂停/切歌和音量滑块。灯、风扇、蜂鸣器展示云 pending、板端结果、物理反馈三层和租约倒计时。
- 仅 SHT31 温湿度为本区真实测量；三种执行器只有输出状态。复用采样，标 UTC 时间；最后有效样本 >5 s 标过期/离线，失败沿用值不得刷新时间。
- `:605,671–677,847–865,937–938,1103–1145` 原 8 s、WS 和下发成功提示改为 5 s、兼容未知帧、health 探测 `/api/health` 和回执驱动；`?demo=1` 不联网。
- 仅新 applied 事件触发 OLED 联动提示：开关灯“拉灯绳”、开关风扇“跑去按按钮”、播歌及外设状态。拒绝、超时和快照不播成功动画；板端动画由固件实现。

## 9. 分阶段验收与风险（实板 UNTESTED）

1. 模拟器/Web：在 `server/` 用 `venv/Scripts/python.exe -m py_compile main.py db.py pipeline.py simulator.py aliyun_iot.py` 和 `venv/Scripts/python.exe -c "import main"`，复现 §5 八组、旧库、401/429、无 ffmpeg。
2. 实板控制：主机假时钟测回绕、重复和租约；opi 整机链接，核对报警波形、风扇保护、云回执延迟与 QoS0 丢失。
3. 配网和音乐：验证切网不重放、可信取流、无曲目与预缓冲失败。
4. OLED 并发：报警、采样、点歌和动画同时运行，记录节拍与内存。待核 SHT31 在线、云物模型容量、版本耗尽和离线消息策略。

## 音频与控制台安全边界

> **音频与控制台仅限隔离实验环境原型，不得接入公网或真实业务网络。**
> 板端 `stream_client` 取流仅支持 `http://` + 数值 IPv4，不解析域名、不支持 TLS/HTTPS。服务端 TLS 反代不能让板端支持 HTTPS；`X-Console-Token` 仍通过明文 HTTP 请求头发送。
> 公网部署前须补齐域名解析、安全传输（TLS 或等效保护）、端到端验证，并分离控制台凭证与设备凭证。BSP 厂商驱动明文日志、缺少生产登录/鉴权及逐设备授权均阻断生产部署；解决前不得使用真实凭据。
