# 联调与现场答辩验收清单

对应实施文档第 8 章三条验收标准。每条给出：操作 → 期望现象 → 证据位置。

## 一、单机验收（开发板 USB 接 PC，串口 COM7 115200-8-N-1）

前置：已完成 WSL2 整机链接与 ST-LINK 烧录（`tools/toolchain/out/OHOS_Image.hex`）；**联网前须确认已在已 `.gitignore` 的 `firmware/device_triples.h` 中配置 2.4GHz Wi-Fi 宏 `APP_WIFI_SSID` / `APP_WIFI_PASSWORD`**（默认 `app_config.h` 仅为占位值，未配置真实 Wi-Fi 将无法连云）。串口助手不要勾选 RTS/DTR 复位。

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

## 二、云端验收（阿里云物联网平台控制台）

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
| C8 | 个人服务器公网页面访问（如 `http://<server>:8000/`） | `/api/health` 返回 `ok:true, amqp_connected:true, simulator:false`，页面实时显示云端遥测并可 2s 内下发控制 |

界面截图见 [docs/screenshots/](<E:\Aiproject\鸿蒙单片机\docs\screenshots>)。

## 四、自动化自检（已在本机实测）

| 项目 | 命令 | 已得结果 |
|---|---|---|
| 算法与鉴权（C） | Ubuntu + gcc 11.4.0：`gcc -std=c99 -Wall -Wextra -O0 -Ifirmware/algo firmware/host_test/test_algo.c firmware/algo/algo_core.c firmware/algo/aliyun_auth.c -lm -o test_algo && ./test_algo` | `PASS=88 FAIL=0`（日志见 `firmware/host_test/expected_cases.md` §6） |
| C 与 Python 数值一致 | `python tools/algo_ref.py --out ref_check.md` 后与 `expected_cases.md` §1–5 diff | 无差异 |
| 固件严格检查与整机链接 | xPack `arm-none-eabi-gcc 14.2.1` `-Wall -Wextra -Werror -DHDF_STUB_STRICT_FORMAT` + WSL2 `/root/ohos/openharmony-v4.0-release` 整机链接 | 6 个 `.c` 零错误零告警；`OHOS_Image.bin/.hex` 758/758 步编译通过（0 未定义符号，已烧录启动验证） |
| 后端接口 | 见 [server/README.md](<E:\Aiproject\鸿蒙单片机\server\README.md>) 实测自检章节 | health/history/alarms/control(400)/WS 全部通过 |
| 前端页面 | ego-browser 渲染验证（demo 与真实后端） | 无 pageErrors，控制/告警日志联动正常 |

## 五、待现场完成的最终验收项

1. 真实 2.4GHz Wi-Fi 凭据（`APP_WIFI_SSID`/`APP_WIFI_PASSWORD` 写入 `firmware/device_triples.h`）重编烧录 → 确认设备 `coldchain01` 在线、2s 周期 `property/post` 进入 `korea` 后端与 Web 页面（2s 内响应控制下发）。
2. `KEY0` 极性修正与 `SHT31` 硬件排查（实板初测 `LIS2DH12 0x19` 与 `NFC 0x55` 已 ACK，但 `SHT31` 在 `0x44`/`0x45` 均未 ACK，待核对硬件连接）。
3. 手机 NFC `UNLOCK:2026` 实物写入、解锁与清空验收（见 §1 A5 步骤）。
