# 冷链监测仪后端（Python FastAPI）

阿里云 IoT 数据接入 + Web 上位机 API，严格实现 `docs/API_CONTRACT.md` 的接口契约。

## 目录

| 文件 | 说明 |
|---|---|
| `main.py` | FastAPI 应用：`/api/health`、`/api/history`、`/api/alarms`、`POST /api/control`、`WS /ws/realtime`，并托管 `../web` 静态前端（`GET /` 返回 `web/index.html`）|
| `db.py` | SQLite 存储（标准库 `sqlite3`）：`telemetry`（遥测）与 `alarm_logs`（报警 / NFC 签收 / 远程解锁 / 重新布防 / 控制记录），带时间与类型索引 |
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
- `POST /api/control` 请求体字段均可选但至少一个：`cmd_lock_state`(0|2)、`cmd_buzzer`(0|1)、`temp_max`、`temp_min`、`tilt_max`；非法值/空请求返回 **400** JSON `{ok:false, sent, cloud, error}`
  - 返回 `{ok, sent, cloud, error?}`；成功下发（或仿真器已应用）后写一条 `alarm_logs`（`remote_unlock`/`rearm`/`control`）并广播 `alarm` 帧
  - 有云凭据时调用 `SetDeviceProperty`（`https://api.iot.<regionId>.aliyuncs.com/`，`Version=2018-01-20`，`Items` 为 JSON 字符串）；凭据缺失时不崩溃，返回 `ok:false` 与明确 `error`（仿真模式下指令作用于本地仿真设备并返回 `cloud.simulated=true`）
- `WS /ws/realtime`：连接后立即推 `{"type":"snapshot","data":{telemetry, alarms}}`，随后推 `{"type":"telemetry","data":TelemetryRow}` 与 `{"type":"alarm","data":AlarmRow}`；客户端发送文本 `ping` 会回 `{"type":"pong","data":{}}`
- `GET /` → `web/index.html`；其余静态资源由 `StaticFiles` 托管

## 阿里云接入约定（`aliyun_env.json`）

- AMQP 鉴权（新版公共实例规范，`iotInstanceId` 非空时才拼该段，末尾**必须**带 `|`）：
  - `username=<clientId>|authMode=aksign,signMethod=hmacsha1,timestamp=<毫秒>,iotInstanceId=<iotInstanceId>,consumerGroupId=<consumerGroupId>,authId=<AccessKeyId>|`
  - `password=base64(HMAC-SHA1(AccessKeySecret, "authId=<AccessKeyId>&timestamp=<毫秒>"))`（签名串为 `authId=...&timestamp=...`，不再是只签 timestamp）
  - `virtual_host=<uid>.<clientId>`（`uid` 取 env 的 `uid` 字段；为空时退化为 `<clientId>`）；端口默认 5671（TLS，SNI 与证书校验主机名为 `amqpHost` 去掉端口后的主机名，如 `iot-06z00hqfmjy48dl.amqp.iothub.aliyuncs.com`）；订阅地址取 `queueName`，为空时用 `consumerGroupId`
  - `amqpHost` 可带 `:5671` 后缀，`aliyun_iot.AliyunAmqpConsumer.host_port()` 会正确拆分 host/port
  - 心跳：`qpid-proton` 会将 `heartbeat`（秒）折算为 `idle-time-out = heartbeat * 500` ms；阿里云要求 `30000 ~ 300000` ms，故 `connect_proton()` 固定使用 `heartbeat=90`（`45000` ms），避免 `heartbeat=30` 被服务端以 `code:9601` 断开
  - 连接 API：`proton >= 0.30`（含 Debian 12 `python3-qpid-proton 0.37.0`）使用 `connect(url="amqps://host:port", ssl_domain=SSLDomain(MODE_CLIENT), sni=host, ...)`
- 属性下发 `SetDeviceProperty`：`Version=2018-01-20`、`Items` 为 JSON 字符串、`IotInstanceId` 非空时作为公共参数传入；纯标准库 HMAC-SHA1 POP 签名。接入点按顺序尝试 `https://api.iot.<regionId>.aliyuncs.com/` → `https://iot.<regionId>.aliyuncs.com/`（前者连接层失败时自动回退）。
- 消息体 `body` 按 base64 解码后取 JSON：支持 `params` 对象、`items` 数组（`identifier/value`）两种物模型形态；仅当含 8 个遥测标识符之一时才入库；设备未带 `ts` 时使用服务器 UTC 时间（ISO8601 带 `Z`）。
- 报警/事件判定（`pipeline.py`）：`lock_state` 变为 1 或报警类型变化 → `alarm`；变为 2 → `nfc_unlock`；从 1/2 回到 0 → `rearm`；远程控制成功 → `remote_unlock`/`rearm`/`control`。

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