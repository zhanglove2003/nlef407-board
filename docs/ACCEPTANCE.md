# 联调与现场答辩验收清单

本清单是验收计划，不是通过记录。PR #5 已并入 `main`；2027-01-02 的显示精简与 I2C 总线恢复在后续修正 PR 中。Issue #1–#4 保持 open。返工后的主机/桩记录与待授权实板项目见[验证状态矩阵](../board-workspace/verification-status.md)。 **仅限隔离实验**，见[安全边界](#音频与控制台安全边界)。

## 一、单机验收（开发板 USB 接 PC，串口 COM7 115200-8-N-1）

前置：先修复并复验退出生命周期和命令拒收，使用示例配置重新构建。ST-LINK 烧录与启动须另获授权；旧版烧录结果不适用于 PR #5。只接隔离实验网络，不使用真实凭据。串口不得触发 RTS/DTR 复位。

| 编号 | 操作 | 期望现象 | 记录 |
|---|---|---|---|
| A1 | 上电/复位，看串口（固件已设为开机自启 `coldchain`） | 自动打印 `coldchain monitor start`、`I2C1 probe ...`、`init done: ...`、`task start: tick=50ms sample=500ms report=2000ms`，每 2s 一条遥测 JSON，含 `temp_raw/temp_filtered/humidity/tilt_angle/accel_g/lock_state/alarm_type/buzzer_on` | 串口日志 |
| A2 | 对着 SHT31 哈气升温，或把 `temp_max` 临时下发为 5℃ | `lock_state=1`、`alarm_type=1`，暖白 LED（PF9/pin 89）500ms 周期快闪、4kHz 蜂鸣器间歇鸣叫、OLED 显示 `TEMP HIGH`（或 `TEMP LOW`），串口打印 `ARMED->ALARM type=1` | 串口 + OLED + 声音 |
| A3 | 把板子倾斜超过 35° 保持 1.5s 以上 | 连续 3 次采样越界后 `alarm_type=3`（OLED `TILT ALARM`）；短促抖动不报警（防误报） | 串口 |
| A4 | 快速拍击/自由落体 | 合加速度 >2.2g 或 <0.3g → `alarm_type=4`（OLED `IMPACT`） | 串口 |
| A5 | 手机写入 `UNLOCK:2026` 并贴近板载 NT3H 天线（步骤见下方「手机 NFC 写入步骤」） | 蜂鸣器响 100ms/停 100ms 响两声，暖白 LED（PF9）常亮，OLED `STATE:UNLOCK`，串口 `unlock by NFC`；标签被清空（再贴无效） | 串口 + OLED + LED |
| A6 | 长按 KEY0 ≥2s | 回到 `ARMED`，`alarm_type=0`，蜂鸣器静音，暖白 LED（PF9）熄灭 | 串口 + LED |
| A7 | 无实物传感器时串口输入 `example coldchain_debug` | 注入 10s 周期演示数据：正常→高温→正常→撞击→正常→倾倒，状态机行为同 A2/A3/A4 | 串口 |

**手机 NFC 写入步骤（Android / iOS 通用）**
1. 安装 **NFC Tools**（或其他支持 NDEF 的 NFC 读写 App），打开手机 NFC 开关。
2. 打开 App → 选择 **写（Write）** → **添加记录（Add a record）** → **文本（Text）**。
3. 内容输入精确 ASCII 字符串：`UNLOCK:2026`（区分大小写、无前后空格），点 **确定**。
4. 点 **写入（Write）**，将手机背部 NFC 感应区贴近开发板板载 NT3H 天线区域，保持静止约 1 秒直至提示写入成功；随后移开手机等待设备 I2C 轮询解锁并自动清空标签。

参考硬件事实（引脚/地址/驱动）见 [docs/HARDWARE_CONSTRAINTS.md](<E:\Aiproject\鸿蒙单片机\docs\HARDWARE_CONSTRAINTS.md>)。

## 二、云端验收（安全阻断解除并获授权后；B3–B6 直发动作均须携带唯一 `cmd_id`）

| 编号 | 操作 | 期望现象 |
|---|---|---|
| B1 | IoT 控制台 → 对应产品 → 设备 → 设备详情 | 设备状态显示 **在线**（设备已联网且三元组正确） |
| B2 | 设备详情 → 物模型数据 / 运行状态 | `temp_raw, temp_filtered, humidity, tilt_angle, accel_g, lock_state, alarm_type, buzzer_on` 每 2s 刷新 |
| B3 | 在线调试 → 属性设置，下发 `cmd_lock_state=2` | 2s 内设备解锁：LED/OLED/蜂鸣器行为同 A5 |
| B4 | 下发 `cmd_lock_state=0` | 设备恢复布防，暖白 LED 熄灭，`lock_state=0` |
| B5 | 下发 `temp_max=5` | 阈值生效，下一采样温度超限即 `alarm_type=1` |
| B6 | 下发 `cmd_buzzer=0` / `cmd_buzzer=1` | `0`：ALARM 中静音，`buzzer_on` 变 0 并立即上报；`1`：触发约 300ms 测试鸣叫 |
| B7 | 服务端订阅（AMQP）消费组 | 后端 `aliyun_env.json` 填好后 `/api/health` 的 `amqp_connected=true`，消息进入 `telemetry` 表 |

配置与获取三元组的路径见 [cloud/ALIYUN_SETUP.md](<E:\Aiproject\鸿蒙单片机\cloud\ALIYUN_SETUP.md>)，配置产物在 `cloud/aliyun_env.json`（含密钥，不入库）。

## 三、上位机验收（个人服务器 / 本地演示）

| 编号 | 操作 | 期望现象 |
|---|---|---|
| C1 | 启动后端：`cd server; .\venv\Scripts\python.exe main.py`（无云凭据自动回退 simulator；无云环境加 `$env:SIMULATOR='1'`） | 控制台打印监听 `http://127.0.0.1:8000` |
| C2 | 浏览器打开 `http://127.0.0.1:8000/` | 顶部显示连接状态与锁状态徽章；3 张卡片有实时数值；主折线图同时滚动 `temp_raw`（橙虚线）与 `temp_filtered`（青实线），可见滤波平滑效果 |
| C3 | 新开终端 `curl http://127.0.0.1:8000/api/health` | `{"ok":true,...}`，`db_rows` 持续增长 |
| C4 | 点击「远程解锁」/「蜂鸣器消音」/「蜂鸣器测试」/「远程重新布防」 | 页面提示下发成功；告警日志新增 `remote_unlock` / `control` / `rearm` 记录（不误报 `nfc_unlock`）；真机联调时端到端（Web → 云 → 设备）**2s 内响应** |
| C5 | 修改 `temp_min`、`temp_max`（`-40..125`）、`tilt_max`（`5..90`）后点「下发阈值」 | 提示成功；后续数据按新阈值判定 |
| C6 | 停掉后端再启动 | 页面先显示离线并按指数退避重连，后端恢复后自动回到在线、曲线续接 |
| C7 | 断网演示：`http://127.0.0.1:8000/index.html?demo=1`（或任意静态服务） | 本地仿真数据渲染，30s 一个周期含温度越限、NFC 解锁、重新布防；不发起网络请求 |
| C8 | 隔离环境内验证访问限制，禁止公网开放 | 服务端未配置令牌时非本机控制和取流返回 403；配置实验令牌后无效令牌返回 401，成功受理不等于已执行 |

界面截图见 [docs/screenshots/](<E:\Aiproject\鸿蒙单片机\docs\screenshots>)。

## 扩展验收清单（D–G）

以下均为待验收项。`UNTESTED` 表示未做实板验证；「主机可测」「服务端可测」只说明验证环境，不代表已通过。执行后记录版本、步骤和证据再勾选。

### D 显示与形象

- [ ] D1 主机可测：在 128×64 帧缓冲中渲染布防、报警、签收及温湿度边界值，检查文字和形象不重叠、不越界；保存对照帧。
- [ ] D2 主机可测：模拟形象动画中途触发报警、解除和页面切换，报警信息优先且旧帧无残留；保存状态序列。
- [ ] D3 UNTESTED：板上依次执行 A2、A5、A6，核对 OLED 状态、形象和读数，检查刷新不阻塞采样、上报与原声光行为；留存录像和串口时间戳。

### E 流式点歌

- [ ] E1 服务端可测：取曲目列表，按 `stream_path` 取流；核对三项 `X-` 音频头、块序号、长度与唯一尾块，留存响应头及解析日志。 标称 256 样本：负载 128 B，含 16 B 块头共 144 B/32 ms；纯负载 4000 B/s，含头 **4500 B/s（36 kbit/s）**。未含 HTTP/TCP/串口/Wi-Fi 开销，两者都不是已验证的稳定安全线。 实板吞吐、抖动和重传均为 UNTESTED；须在 MQTT 与遥测并发下实测后再定采样率，变更须重新协商协议。
- [ ] E2 主机可测：按块协议向量逐样本比对 PCM，覆盖分片、跨块状态、奇数尾块和坏头/截断；坏块不得输出，记录首个差异或错误码。
- [ ] E3 服务端可测：缺曲目 ID 时拒绝播放；模拟预缓冲成功与流不可用，核对 `accepted → applied` 或拒绝原因 8，保存 WS 帧。
- [ ] E4 UNTESTED：实板点播、暂停、切歌、调整音量、停止及断网，核对实际声音与播放遥测，确认不阻塞报警和采样；留存视频与串口日志。

### F NFC 配网

- [ ] F1 主机可测：分别解析签收文本、`nlef407://setup`、控制台 URI 和异常记录；仅合法签收文本可触发签收，导航不携带密钥，控制台 URI 不超过 48 字符；记录解析结果。
- [ ] F2 主机可测：模拟 `/scan`、`/connect` 和 `/status`，核对 202 先返回再试连，覆盖错误码 0..7；记录脱敏响应，区分 Wi-Fi、互联网和云状态。
- [ ] F3 UNTESTED：手机碰一碰进入配网，扫描并先输错再改正密码，轮询至取得 IP 且云连接成功；核对控制台导航和 A5 签收互不干扰，保存脱敏截图。

### G 统一控制台

- [ ] G1 服务端可测：旧五键请求自动补齐 ID、TTL 与版本；拒绝空动作、锁值 1 及越界倾角；验证播放与其他外设混合请求被整单拒绝（HTTP 返回 400，设备或模拟器回 `rejected(2)`、`reason=2`）；模拟旧遥测不误报成功，保存 HTTP 与 WS 消息。
- [ ] G2 主机可测：模拟重复、过期、陈旧版本、计数回绕、断线重连及重启，重复不再次执行，离线不重放，按启动标识和版本刷新；保存回执序列。 补测直发 Alink 缺 `cmd_id`：不得执行；有可关联信封 ID 时回 400。另测畸形信封及拒收队列耗尽，不承诺不可关联请求有回复。
- [ ] G3 服务端可测：比对控制响应、命令详情、快照和实时帧，区分 pending、板端执行和物理反馈。原 ID 的 applied 与 timeout 均保留在审计历史，最新显示「已超时回默认」，重复请求不覆盖原状态；保存查询结果。（见契约「控制、历史与 WS」「鉴权、限流与持久化」：按 ID 查最新对象，未知返回 404；云端下发失败且无回执时为 `failed`、`reason` 为 `NULL`，分别验证云端失败与设备回执两种先后到达顺序，均以真实回执为准；纯回执或纯状态帧不增加采样历史、不刷新 `telemetry.ts`。）
- [ ] G4 服务端可测：启用令牌后无有效请求头不可写控制或取流；同 IP 在 10 s 内第 61 次请求返回 429。检查空令牌时的启动告警、审计记录和重启后数据；留存脱敏日志。（见契约「鉴权、限流与持久化」：未设令牌或令牌为空时仅本机可写控制或取流，非本机返回 403 JSON 并记审计；其他只读接口与 WS 不受限。）
- [ ] G5 UNTESTED：先核 PF9 与报警抢占。风扇默认禁用时应返回 unsupported；只有另获授权、确认 MOS 负载及保护并启用后，才测 PA8。租约自然到期 `(4,0)`、报警抢占 `(4,5)`、报警期间新人工命令 `(2,5)`；确认消音可用，不虚构转速，保存波形与回执。

### 主机测试与远端编译验证

- [ ] 同步待验收版本后，在 `firmware/host_test/` 逐组复跑 `test_<组名>.c`，保存编译命令、PASS/FAIL 与退出码。本次返工固件主机/桩七组共 **1271/1271**：algo 88/88、display 132/132、audio 58/58、provision 78/78、console 246/246、provision_service 87/87、mqtt_reject 582/582。
- [ ] 加跑 `test_provision_service.c`（`-pthread`、`-Ihost_test/stubs_prov`）和 `test_mqtt_reject.c` 的 ASan + UBSan 版本，核对停止/重启、迟到任务清理与拒收回执；两项仅供主机/桩使用，不进 GN，重复运行不重复计数。实板仍为 **UNTESTED**。
- [ ] 主机可测：同步待验收版本后，远端整机编译执行 `ssh opi '~/ohos-nlef407/build.sh'`，核对退出码 0、链接无错误和产物时间戳，保存构建日志。编译通过不替代实板测试。

## 四、历史基线自检（非 PR #5 验证结果）

| 项目 | 命令 | 已得结果 |
|---|---|---|
| 算法与鉴权（C） | Ubuntu + gcc 11.4.0：`gcc -std=c99 -Wall -Wextra -O0 -Ifirmware/algo firmware/host_test/test_algo.c firmware/algo/algo_core.c firmware/algo/aliyun_auth.c -lm -o test_algo && ./test_algo` | `PASS=88 FAIL=0`（日志见 `firmware/host_test/expected_cases.md` §6） |
| C 与 Python 数值一致 | `python tools/algo_ref.py --out ref_check.md` 后与 `expected_cases.md` §1–5 diff | 无差异 |
| 固件严格检查与整机链接 | xPack `arm-none-eabi-gcc 14.2.1` `-Wall -Wextra -Werror -DHDF_STUB_STRICT_FORMAT` + WSL2 `/root/ohos/openharmony-v4.0-release` 整机链接 | 6 个 `.c` 零错误零告警；`OHOS_Image.bin/.hex` 758/758 步编译通过（0 未定义符号，已烧录启动验证） |
| 后端接口 | 见 [server/README.md](<E:\Aiproject\鸿蒙单片机\server\README.md>) 实测自检章节 | health/history/alarms/control(400)/WS 全部通过 |
| 前端页面 | ego-browser 渲染验证（demo 与真实后端） | 无 pageErrors，控制/告警日志联动正常 |

## 五、待现场完成的最终验收项

1. 先在授权的隔离环境用实验数据验证 Wi-Fi/NFC 与 HTTP 流播放。真实云 MQTT/AMQP 端到端验收待安全阻断消除及另行授权，分别取证平台受理、设备回执和物理反馈。
2. `KEY0` 极性与实板复测（SHT31 多次 no ACK 已定位为 SWD 复位打断 I2C 读后从机拉低 SDA；`sensor_drv.c` 已加 PB8 9 个 SCL 脉冲 + STOP 的开机总线恢复，最终烧录 `sht31=1 lis2dh12=1 nfc=1`，实时温度 29.10℃、湿度 20.78%）。
3. 手机 NFC `UNLOCK:2026` 实物写入、解锁与清空验收（见 §1 A5 步骤）。

## 音频与控制台安全边界

> **音频与控制台仅限隔离实验环境原型，不得接入公网或真实业务网络。**
> 板端 `stream_client` 取流仅支持 `http://` + 数值 IPv4，不解析域名、不支持 TLS/HTTPS。服务端 TLS 反代不能让板端支持 HTTPS；`X-Console-Token` 仍通过明文 HTTP 请求头发送。
> 公网部署前须补齐域名解析、安全传输（TLS 或等效保护）、端到端验证，并分离控制台凭证与设备凭证。BSP 厂商驱动明文日志、缺少生产登录/鉴权及逐设备授权均阻断生产部署；解决前不得使用真实凭据。
