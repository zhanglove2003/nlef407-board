# 冷链监测仪后端（Python FastAPI）

阿里云 IoT 数据接入 + Web 上位机 API，严格实现 `docs/API_CONTRACT.md` 的接口契约。

## 目录

| 文件 | 说明 |
|---|---|
| `main.py` | FastAPI 应用：监测、控制、命令查询、点歌、`WS /ws/realtime`，并托管 `../web` 静态前端 |
| `db.py` | SQLite 存储（标准库 `sqlite3`）：`telemetry`、`alarm_logs`、`commands`、`audit_log` |
| `audio_stream.py` | 本地曲目目录与 IMA-ADPCM 块编码；缺失时改用静态曲目存在性判断，无法编码 |
| `pipeline.py` | 公共数据管道：入库 → 状态/报警跳变判定写 `alarm_logs` → 线程安全广播到 WebSocket；真实数据与仿真数据共用 |
| `aliyun_iot.py` | 阿里云接入：AMQP 服务端订阅消费端（优先 `qpid-proton`，断线指数退避重连）+ `SetDeviceProperty` 属性下发（纯标准库 HMAC-SHA1 POP 签名，不依赖 SDK）|
| `simulator.py` | 本地仿真设备：每 500ms 一条遥测，温度在 2~30℃ 附近漂移，周期性超温/倾倒/撞击报警，降温后模拟 NFC 签收解锁与重新布防 |
| `requirements.txt` | 依赖清单（`qpid-proton` 为可选依赖，见文件内注释）|
| `selftest_cloud.py` | 云端自检脚本：用真实 `aliyun_env.json` 实调 `SetDeviceProperty` 验证签名/实例参数，并打印脱敏的 AMQP 参数拼装结果 |
| `probe_amqp.py` | 真实 AMQP 建链探针（需在装有 qpid-proton 的 Linux 主机运行）：连接 amqps 5671、attach receiver、保持 N 秒并打印结果与错误 condition 原文 |
| `.env.example` | 环境变量示例（仅供参照，后端不强制加载 `.env` 文件；可在 shell 中 export 或在 IDE 启动配置中设置）|

## 安装

```powershell
cd E:\Aiproject\鸿蒙单片机\server
& 'C:\Program Files\PyManager\python.exe' -m venv venv
.\venv\Scripts\python.exe -m pip install -r requirements.txt -i https://pypi.tuna.tsinghua.edu.cn/simple
```

> `qpid-proton` 在 Windows + Python 3.12 上没有预编译 wheel（`--only-binary=:all:` 报 `No matching distribution found`），
> `requirements.txt` 已用 `platform_system != "Windows"` 标记为仅非 Windows 安装。
> 缺少该模块时 `aliyun_iot.PROTON_AVAILABLE=False`：有云凭据但无 proton 会自动回退 simulator；`SIMULATOR=1` 完全不依赖它。

## 启动

```powershell
cd E:\Aiproject\鸿蒙单片机\server

# 1) 本地仿真演示（推荐离线演示/自测）
$env:SIMULATOR='1'; .\venv\Scripts\python.exe main.py            # http://127.0.0.1:8000
.\venv\Scripts\python.exe main.py --simulator --port 8010        # 8000 被占用时换端口

# 2) 默认模式：读取 ..\cloud\aliyun_env.json（或环境变量），凭据齐全且装了 qpid-proton 走真实 AMQP；
#    否则自动回退 simulator，并在 /api/health 的 simulator 字段体现
.\venv\Scripts\python.exe main.py

# 3) 生产（Linux 服务器，托管 web 静态文件，多客户端）
uvicorn main:app --host 0.0.0.0 --port 8000 --workers 1
#   注意：WebSocket 广播状态在单进程内存中，必须保持 --workers 1（如需多进程需外接 Redis 等消息总线）
```

> 本次实测环境：端口 8000 已被另一后台进程（PID 24500，`server/main.py --simulator --port 8000`）占用，因此改用 **8010** 端口完成全部实测：
> `$env:SIMULATOR='1'; .\venv\Scripts\python.exe main.py --port 8010`（测试后已停止，8010 已释放；8000 上的进程不是本任务启动，未处理）。
> 数据库日志模式默认 `TRUNCATE`（见 `db.py` 注释）：默认 DELETE/WAL 在本机沙箱重定向文件系统上提交失败；普通服务器可用 `DB_JOURNAL_MODE=WAL`。

## 环境变量

| 变量 | 默认值 | 说明 |
|---|---|---|
| `SIMULATOR` | 未设置 | `1/true/yes/on` 强制本地仿真（等效命令行 `--simulator`）|
| `SIM_INTERVAL` | `0.5` | 仿真遥测间隔（秒）|
| `CONSOLE_TOKEN` | 空 | 控制与音乐流的共享令牌；空时启动告警，仅允许本机访问控制与取流 |
| `CONSOLE_BASE_URL` | 空 | 对外基础 URL，设置后用于 OpenAPI 的服务地址；不要含令牌 |
| `MEDIA_DIR` | `server/media` | WAV 曲目目录，建议使用绝对路径 |
| `COMMAND_TTL_MS` | `10000` | 命令默认有效期（1000..60000 ms），从设备接收起算 |
| `MANUAL_TIMEOUT_MS` | `60000` | LED / 风扇默认人工租约（1..600000 ms） |
| `RATE_LIMIT_MAX` | `60` | 同一 IP 在窗口内的控制与流请求合计上限 |
| `RATE_LIMIT_WINDOW_S` | `10` | 固定窗口秒数（正整数，单进程内存计数） |
| `HOST` / `PORT` | `127.0.0.1` / `8000` | 监听地址与端口（也可用 `--host/--port`）|
| `DB_PATH` | `server/data/coldchain.db` | SQLite 文件路径 |
| `DB_JOURNAL_MODE` | `TRUNCATE` | SQLite journal_mode |
| `WEB_DIR` | `../web`（相对 `server/`）| 前端静态目录 |
| `LOG_LEVEL` | `INFO` | 日志级别 |
| `ALIYUN_ENV_PATH` | `../cloud/aliyun_env.json` | 阿里云配置文件路径 |
| `ALIYUN_PRODUCT_KEY` `ALIYUN_DEVICE_NAME` `ALIYUN_DEVICE_SECRET` `ALIYUN_REGION_ID` `ALIYUN_ACCESS_KEY_ID` `ALIYUN_ACCESS_KEY_SECRET` `ALIYUN_IOT_INSTANCE_ID` `ALIYUN_UID` `ALIYUN_AMQP_HOST` `ALIYUN_AMQP_PORT` `ALIYUN_CONSUMER_GROUP_ID` `ALIYUN_CLIENT_ID` `ALIYUN_QUEUE_NAME` | 空 | 覆盖 `aliyun_env.json` 对应字段 |
| `AMQP_TLS_VERIFY` | `1` | 设为 `0` 时关闭 AMQP TLS 证书校验（仅调试）|

## 接口速查

- `GET /api/health` → `{ok, amqp_connected, db_rows, last_ts, simulator}`
- `GET /api/history?limit=50` → `{items:[TelemetryRow], count}`，按时间升序（旧→新），`limit` 1..2000
- `GET /api/alarms?limit=100` → `{items:[AlarmRow]}`，按时间倒序（新→旧），`limit` 1..5000
- `POST /api/control` → `{ok,sent,cloud,error?,request_id,cmd_id,status,detail}`，详见下文。
- `GET /api/commands?limit=50`（1..500）→ `{"commands":[...]}`，最新创建的在前；`GET /api/commands/{cmd_id}` 返回该 ID 的最新命令对象（历史回执另存审计），找不到返回 404 JSON。
- `GET /api/music/tracks` → `{"tracks":[...]}`；`GET /api/music/stream/{track_id}` 返回二进制流。
- `WS /ws/realtime`：连接后先发 `{"type":"snapshot","data":{"telemetry":...,"alarms":[...],"commands":[...],"music":...}}`，含最新遥测、最近 50 条告警、最近 20 条命令与当前音乐状态。原 `telemetry` / `alarm` 帧仍使用 `data`；文本 `ping` 回复 `{"type":"pong","data":{}}`。
- `GET /` 和 NFC 导航 `GET /console?d=<设备ID>` 均直接返回 `web/index.html`，保留浏览器地址中的 `d`。设备 ID 仅用于导航，不授予控制权限，不下发命令。其余静态资源由 `StaticFiles` 托管。

### 鉴权与部署边界

配置 `CONSOLE_TOKEN` 后，**控制 POST 和音乐流 GET** 都要带 `X-Console-Token` 请求头。缺失或错误返回 `401 {"ok":false,"detail":"unauthorized"}`；同一 IP 的两个接口共享限额，失败也计数，超限返回 `429 {"ok":false,"detail":"rate_limited"}`。不要把令牌放到 URL、固件日志、NFC 或静态前端中。

**未设置令牌时，控制与音乐流仅允许 `127.0.0.1`、`::1`、`localhost`。** 其他来源返回 `403 {"ok":false,"detail":"未配置 CONSOLE_TOKEN：仅允许本机访问控制与取流"}`，审计记为 `auth_local_only / denied`。无论是否设置令牌，遥测、告警、命令明细、曲目元数据和 WebSocket 仍未强制鉴权。生产环境应通过 HTTPS/WSS、网络访问控制或反向代理保护整个站点；反向代理可能把所有连接显示成本机，部署前必须设置令牌并只信任指定代理转发的客户端 IP。计数与 WS 广播均不跨进程。

### 控制与执行回执

至少提供一个动作：原有 `cmd_lock_state`（0/2，1 为报警，拒绝下发）、`cmd_buzzer`（0 消音 / 1 测试鸣叫 300 ms）、`temp_min`、`temp_max`（-40..125，下限须低于上限。单边修改使用模拟器当前阈值或设备最近上报的另一侧阈值校验，不补发另一侧；另一侧未知时仍须存在合法配对，因此 `temp_min` 取 [-40, 125)，`temp_max` 取 (-40, 125]）、`tilt_max`（5..90），或 `cmd_led`、`cmd_fan`（0/1）、`cmd_music`（0 停止 / 1 播放 / 2 暂停 / 3 下一首）、`cmd_volume`（0..100）。播放必须提供目录中已有的 `cmd_track_id`（1..32 位 `[A-Za-z0-9_.-]`）；无编码模块时仍校验目录，缺失曲目返回 400，模拟器对已知但无法取流的曲目回 `rejected`（原因 8）。未知字段拒绝，**校验失败沿用原有 400**，保留 `ok:false`、`sent`、`cloud`、`error`，追加 `detail`。

`cmd_music` 四种动作均须与灯、风扇、锁、蜂鸣器、温度和倾角阈值分单；混合请求整单拒绝，不启动租约或播放。可同时携带 `cmd_volume`、曲目 ID 和命令元数据（包括 `manual_timeout_ms`，不单独启动租约）。不含 `cmd_music` 时可将音量与外设控制合并。

```json
{"cmd_id":"fan_7","cmd_ttl_ms":10000,"state_version":0,"cmd_fan":1,"manual_timeout_ms":5000}
```

- `cmd_id` 为应用命令 ID（1..32 位 `[A-Za-z0-9_-]`，省略生成 16 位 hex），不同于每次 HTTP 请求的 UUID `request_id`。`state_version` 取 0..2147483647，默认 0 不检查版本。`manual_timeout_ms` 可选 0..600000，0 或省略使用默认租约。元数据、租约和曲目 ID 单独不算动作。
- 先登记命令，再下发。`ok:true,status:"pending"` 仅表示已受理，不保证执行或物理输出。模拟器失败时返回 `ok:false` 及实际 `status`、`reason` 和 `error`，如排队超出 TTL 为 `expired`（原因 4），拒绝为 `rejected`；云端下发失败且尚无设备回执时返回 `ok:false,status:"failed",reason:null,detail:"云端下发失败，设备未收到命令"`，保留原 `error`，不冒充设备拒绝。强制仿真仅操作本地；非强制且 OpenAPI 已配置时走 `SetDeviceProperty`，不以模拟输出冒充真实回执。
- `failed` 不是设备终态。若设备先回执而云请求随后报错，HTTP 仍保留 `ok:false` 和 `error`，但 `status` 与 `reason` 以实际回执为准；若云端先报错，随后到达的真实回执可覆盖 `failed`。
- 报警优先于人工控制，拒绝新的 LED / 风扇控制（原因 5）。租约自然到期或被报警抢占后按原 `cmd_id` 上报 `timeout`（原因 0 或 5），覆盖此前 `applied` 状态。重复命令的 `duplicate` 不覆盖首次结果。
- `commands` 按原 `cmd_id` 单调更新，保留首次请求及其动作。只有 `pending` 可写 `failed`（原因 `NULL`）；`pending` / `failed` 可接收首次设备回执，`accepted` 可推进到 `applied`、`rejected` 或 `expired`。已有终态只允许 `applied → timeout`。`duplicate` 不覆盖已有行。迟到的原始回执仍进入审计和 WS，不回退命令查询或快照的状态。
- 命令记录含 `cmd_id,request_id,device,payload,status,reason,created_ts,updated_ts`。`commands` 保存每个 ID 最新状态（`pending | accepted | applied | rejected | expired | timeout | duplicate | failed`），时间为 Unix 秒，`payload` 在 API 中是对象。`audit_log` 记录时间、IP、动作、命令 ID 和结果，包含鉴权失败、限流、控制、流响应及设备回执。两表通过 `CREATE TABLE IF NOT EXISTS` 自动创建。
- `telemetry` 表及 `/api/history` 仍只含旧列。新实时字段为 `boot_id,state_version,led_state,fan_state,manual_active,music_state,music_track_id,music_volume,cmd_id,cmd_result,cmd_reason`，旧设备缺省为 0 或空串。状态变化时 WS 增发下列帧（`cmd_result` 0..5 依次为 accepted、applied、rejected、expired、timeout、duplicate）。

```jsonl
{"type":"command","cmd":{"cmd_id":"fan_7","request_id":"12345678-1234-4abc-8def-123456789abc","status":"applied","result":1,"reason":0,"ts":"2026-01-01T12:00:00.000Z"}}
{"type":"music","music":{"state":1,"track_id":"demo_chime","volume":35,"ts":"2026-01-01T12:00:01.000Z"}}
```

### 音乐流与离线测试

在项目根目录运行 `python server/tools/make_demo_audio.py`，会在 `server/media/` 生成三组演示 WAV 和同名 JSON。自备媒体推荐 8000 Hz、单声道、16 位 PCM WAV。以曲目清单返回的 `id` 下发 `cmd_track_id`，使用 `stream_path` 获取音频，不要自行拼接文件路径。取流时未知 ID 返回 404 JSON。缺少 `audio_stream` 时按媒体目录中 `<id>.json` 或 `<id>.wav` 常规文件判定曲目是否存在，清单及已知曲目取流返回 503。正常仿真播放先回 `accepted` 并进入预缓冲，随后回 `applied`。模拟器收到下一首（`cmd_music=3`）时优先播放指定 `cmd_track_id`；省略 ID 则轮转，显式 ID 不存在或歌单为空时回 `rejected`（原因 7），不误播其他曲目。

成功流为 `application/octet-stream`，响应头 `X-Audio-Format: ima-adpcm-block-v1`、`X-Sample-Rate: 8000`、`X-Block-Samples: 256`、`Cache-Control: no-store`。首块魔数 `AD`；HTTP 分片不一定是块边界，按[块协议](../protocol/audio/ima_block_v1.md)读取每块头与负载。

安装依赖后，在 `server/` 下用 `python -m unittest tests.test_console_api -v`（Windows 可用 `.\venv\Scripts\python.exe -m unittest tests.test_console_api -v`）。测试使用临时 SQLite、进程内 ASGI 和模拟云调用，不绑定端口、不读真实云配置、不联网。未安装音频模块或没有演示媒体时会跳过对应测试。

## 阿里云接入约定（`aliyun_env.json`）

- AMQP 鉴权（新版公共实例规范，`iotInstanceId` 非空时才拼该段，末尾**必须**带 `|`）：
  - `username=<clientId>|authMode=aksign,signMethod=hmacsha1,timestamp=<毫秒>,iotInstanceId=<iotInstanceId>,consumerGroupId=<consumerGroupId>,authId=<AccessKeyId>|`
  - `password=base64(HMAC-SHA1(AccessKeySecret, "authId=<AccessKeyId>&timestamp=<毫秒>"))`（签名串为 `authId=...&timestamp=...`，不再是只签 timestamp）
  - `virtual_host=<uid>.<clientId>`（`uid` 取 env 的 `uid` 字段；为空时退化为 `<clientId>`）；端口默认 5671（TLS，SNI 与证书校验主机名为 `amqpHost` 去掉端口后的主机名，如 `iot-06z00hqfmjy48dl.amqp.iothub.aliyuncs.com`）；订阅地址取 `queueName`，为空时用 `consumerGroupId`
  - `amqpHost` 可带 `:5671` 后缀，`aliyun_iot.AliyunAmqpConsumer.host_port()` 会正确拆分 host/port
  - 心跳：`qpid-proton` 会将 `heartbeat`（秒）折算为 `idle-time-out = heartbeat * 500` ms；阿里云要求 `30000 ~ 300000` ms，故 `connect_proton()` 固定使用 `heartbeat=90`（`45000` ms），避免 `heartbeat=30` 被服务端以 `code:9601` 断开
  - 连接 API：`proton >= 0.30`（含 Debian 12 `python3-qpid-proton 0.37.0`）使用 `connect(url="amqps://host:port", ssl_domain=SSLDomain(MODE_CLIENT), sni=host, ...)`
- 属性下发 `SetDeviceProperty`：`Version=2018-01-20`、`Items` 为 JSON 字符串、`IotInstanceId` 非空时作为公共参数传入；纯标准库 HMAC-SHA1 POP 签名。接入点按顺序尝试 `https://api.iot.<regionId>.aliyuncs.com/` → `https://iot.<regionId>.aliyuncs.com/`（前者连接层失败时自动回退）。
- 消息体 `body` 按 base64 解码后取 JSON：支持 `params` 对象、`items` 数组（`identifier/value`）两种物模型形态；接收旧遥测、扩展输出及独立命令回执，纯回执不新增传感器采样；设备未带 `ts` 时使用服务器 UTC 时间（ISO8601 带 `Z`）。
- 报警/事件判定（`pipeline.py`）：`lock_state` 变为 1 或报警类型变化 → `alarm`；本地签收变为 2 → `nfc_unlock`；从 1/2 回到 0 → `rearm`；远程下发成功 → `remote_unlock`/`rearm`/`control`。
- 带回执的锁变化按 `cmd_id` 匹配 `commands.payload.cmd_lock_state`，不依赖最近一次下发或云端返回顺序。即使云端报错或服务重启，匹配的远程解锁也不会记为 NFC；缺少原请求的 `applied` / `duplicate` 同帧解锁也不推断签收。无回执的旧设备或拆帧上报仅以 10 秒目标状态窗口兜底。

## 云端自检脚本 `selftest_cloud.py`

```powershell
cd E:\Aiproject\鸿蒙单片机\server
.\venv\Scripts\python.exe selftest_cloud.py                 # AMQP 参数拼装打印 + OpenAPI 实调 SetDeviceProperty
.\venv\Scripts\python.exe selftest_cloud.py --amqp-only     # 只打印 AMQP 连接参数（不联网）
.\venv\Scripts\python.exe selftest_cloud.py --openapi-only  # 只实调 OpenAPI
```

脚本不会输出任何密钥明文：`authId`/`productKey` 脱敏，`password` 只打印长度；并用独立实现复算 password 签名与 `build_auth()` 比对。

### 本次云端实测记录（2026-12-28，真实 `cloud/aliyun_env.json`，13 字段齐全）
- 配置识别：`amqp_configured=True`、`openapi_configured=True`；`qpid-proton` 仍不可用（`PROTON_AVAILABLE=False`）。
- AMQP 参数拼装（脱敏）：
  - host/port：`iot-06z00hqfmjy48dl.amqp.iothub.aliyuncs.com:5671`（TLS，SNI=host，证书校验开启）
  - virtual_host：`<uid>.coldchain_backend_01`；receiver address：`consumerGroupId`
  - username：`coldchain_backend_01|authMode=aksign,signMethod=hmacsha1,timestamp=<ms>,iotInstanceId=iot-06z00hqfmjy48dl,consumerGroupId=<group>,authId=<脱敏>|`（`iotInstanceId` 已拼入，末尾带 `|`）
  - password：隐藏，长度 28 字符（base64 的 20 字节 HMAC-SHA1）；独立复算签名串 `authId=<AccessKeyId>&timestamp=<ms>` 一致
- OpenAPI 实调 `SetDeviceProperty`（`Items={"cmd_buzzer":0}`，设备 `coldchain01`）：
  - `https://api.iot.cn-shanghai.aliyuncs.com/` 在本机网络下 TLS 握手被中断（`SSL: UNEXPECTED_EOF_WHILE_READING`，经系统代理/直连均如此），自动回退到 `https://iot.cn-shanghai.aliyuncs.com/`
  - 回退后真实返回（HTTP 200）：`{"Code":"iot.messagebroker.HALFCONN","Success":false,"ErrorMessage":"","RequestId":"01A2BA55-F338-5292-85E7-B2CED69B3DD8"}` —— 属于云端业务/路由类错误，**不是** `SignatureDoesNotMatch` / `InvalidAccessKeyId*`
  - 对照实验：同一端点同一参数仅把 `Signature` 改成错误值（新 nonce）→ HTTP 400 `SignatureDoesNotMatch`（"Specified signature is not matched with our calculation"）；复用 nonce → `SignatureNonceUsed`。说明该端点确实校验签名，而我们的签名已通过认证；由于 `api.iot.*` 接入点在本机不可达，未进一步拿到 `iot.device.NotOnline` 级别的设备状态错误
- AMQP 真实连接实测（2026-12-28，远程 Linux `korea`）：
  - 环境：`Debian GNU/Linux 12 (bookworm)` `x86_64`，`Python 3.11.2`，`python3-qpid-proton 0.37.0-2+b1`；仅临时上传 `aliyun_iot.py` 与 `cloud/aliyun_env.json` 至 `/root/coldchain_amqp`，验证完成后已 `rm -rf /root/coldchain_amqp` 清理（无密钥残留）。
  - TLS：`iot-06z00hqfmjy48dl.amqp.iothub.aliyuncs.com:5671`，`TLSv1.3` / `TLS_AES_256_GCM_SHA384`，证书 `*.server-iothub.aliyuncs.com`（SAN 含 `*.amqp.iothub.aliyuncs.com`，签发者 `GlobalSign GCC R1 OV TLS CA 2025`），`tls_verify=True` 校验通过。
  - 实测中定位并修复了 `aliyun_iot.py` 的两处真实协议问题（以及验证 `proton 0.37` 的现代连接 API）：
    1. `build_auth()` 生成的 `username` 缺少末尾竖线 `|` → 服务端返回 `@sasl-outcome [code=0x4]` 并断开（`amqp:connection:framing-error: connection aborted`）；补上末尾 `|` 后立即返回 `@sasl-outcome [code=0x0]`。（同时确认 `iotInstanceId` 不可省略：去掉后仍返回 `code=0x4`。）
    2. `connect_proton()` 的 `heartbeat=30` 被 `qpid-proton` 换算为 `idle-time-out=15000` ms → 服务端以 `code:9601 ("invalid idleTimeout value 15000, should be 30000 ~ 300000")` 关闭连接；改为 `heartbeat=90`（`45000` ms）后连接稳定保持。
    3. （此前已兼容）`proton >= 0.30` 必须使用 `url="amqps://host:port"` + `SSLDomain(MODE_CLIENT)` + `sni=host`。
  - 修复后复测（直接使用 `aliyun_iot.AliyunAmqpConsumer` + 独立 10s receiver attach 检查，全程 `tls_verify=True`）：
    - `AliyunAmqpConsumer`: `started=True`，约 0.55s 进入 `connected=True`（日志：`连接已建立`、`订阅链路已打开`），保持 12.0s 无错误（`last_error=""`，`params_count=0`——设备 `coldchain01` 仍为 `UNACTIVE`），`stop()` 后 `connected=False`、`thread_alive=False`。
    - Receiver attach 检查：`{"opened": true, "receiver_attached": true, "timer_fired": true, "messages": 0, "elapsed_sec": 10.13, "errors": []}`。
    - 结论：**阿里云 AMQP 5671 TLS + SASL PLAIN + consumerGroup receiver attach 全链路真实通过**。

## 实测自检（无云环境）

```powershell
# HTTP
Invoke-RestMethod http://127.0.0.1:8000/api/health
Invoke-RestMethod 'http://127.0.0.1:8000/api/history?limit=5'
Invoke-RestMethod 'http://127.0.0.1:8000/api/alarms?limit=5'
Invoke-RestMethod http://127.0.0.1:8000/api/control -Method Post -ContentType 'application/json' -Body '{"cmd_buzzer":0}'
# 非法值（预期 HTTP 400）
try { Invoke-RestMethod http://127.0.0.1:8000/api/control -Method Post -ContentType 'application/json' -Body '{"cmd_lock_state":5}' } catch { $_.Exception.Response.StatusCode.value__ }

# WebSocket（venv 已带 websockets 库）
.\venv\Scripts\python.exe -c "import asyncio,websockets; ..."
```
