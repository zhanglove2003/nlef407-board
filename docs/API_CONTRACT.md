# 冷链监测仪 项目契约（所有子任务必须遵守）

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

## 运行与验证约定
- 后端必须支持 `SIMULATOR=1`（环境变量）或 `python main.py --simulator`：无阿里云凭据时本地模拟设备数据（500ms 一条、周期越界演示），保证前端可离线演示与自测。默认端口 8000，`http://127.0.0.1:8000`。
- 云配置从 `cloud/aliyun_env.json`（或环境变量）读取；该文件缺失时后端不得崩溃，应回退到 simulator 并在 `/api/health` 中体现。

### cloud/aliyun_env.json 字段约定（云端子任务产出，后端读取）
```json
{"productKey":"...","deviceName":"...","deviceSecret":"...","regionId":"cn-shanghai","accessKeyId":"...","accessKeySecret":"...","iotInstanceId":"iot-06z00hqfmjy48dl","uid":"...","amqpHost":"...","amqpPort":5671,"consumerGroupId":"...","clientId":"...","queueName":"..."}
```
缺失字段可为空串；后端需容错。严禁把真实密钥提交进文档/前端/最终答复。
