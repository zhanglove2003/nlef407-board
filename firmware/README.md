# 智能冷链 / 精密物品运输监测仪 — 设备端固件（NOH-MI / nlef407）

OpenHarmony v4.0-release **LiteOS-M** 固件源码，目标板为新大陆 NLE-liteos 鸿蒙 M4 轻设备开发套件
（STM32F407ZGT6）。硬件事实见 [`docs/HARDWARE_CONSTRAINTS.md`](../docs/HARDWARE_CONSTRAINTS.md)，
物模型/接口契约见 [`docs/API_CONTRACT.md`](../docs/API_CONTRACT.md)。

[固件代码图谱](../docs/codegraph/README.md)提供启动、采样、联网、调参和语音路径，以及完整 JSON、GraphML 与重建方法。

## 1. 功能与目录

```
firmware/
├── BUILD.gn                    # GN 模块定义（复制到 example/C8_coldchain/ 后使用）
├── app_main.c                  # e_shell 案例入口 `e coldchain`，isAutoRun=1 上电自启
├── app_monitor.c / .h          # 500ms 采样 + N=5 滤波 + 倾角/撞击判定 + 三态状态机 + OLED/LED/蜂鸣器
├── sensor_drv.c / .h           # SHT31 / LIS2DH12 / NFC NT3H1X(I2C) / PWM1 蜂鸣器 / GPIO LED+KEY / OLED 适配
├── iot_mqtt.c / .h             # ESP-12F Wi-Fi + 阿里云 Alink MQTT（上报/订阅/重连）
├── device_triples.example.h    # 三元组模板（真实值由 tools/gen_device_config.py 生成 device_triples.h）
├── include/
│   └── app_config.h            # 全部可调宏：I2C/PWM/GPIO/NFC/时序/阈值/WiFi
├── algo/
│   ├── algo_core.c / .h        # 纯算法（无 OHOS 依赖）：滑动平均/合加速度/pitch roll tilt/撞击/倾斜确认/告警分类
│   └── aliyun_auth.c / .h      # 纯 C SHA-256 / HMAC-SHA256 / 阿里云 MQTT 鉴权参数生成
└── host_test/
    ├── test_algo.c             # 主机侧 C 自检（88 项断言）
    └── expected_cases.md       # Python 参考用例表 + gcc 实测输出（PASS=88 FAIL=0）
```

## 2. 关键行为约定

| 项 | 约定 |
|---|---|
| 采样/上报 | 采样 500ms；上报 2s 周期，`lock_state/alarm_type/buzzer_on` 任一变化立即上报 |
| 滤波 | 温度 N=5 滑动平均（窗口未满取已有均值），上报同时带 `temp_raw` 与 `temp_filtered` |
| 倾角 | `pitch=atan2(ax,√(ay²+az²))·180/π`，`roll=atan2(ay,√(ax²+az²))·180/π`，`tilt_angle=max(|pitch|,|roll|)` |
| 撞击 | 合加速度 `sqrt(ax²+ay²+az²)` > 2.2g 或 < 0.3g → `alarm_type=4` |
| 倾倒 | `tilt_angle > tilt_max`（默认 35°）**连续 3 次**采样（1.5s）才确认 → `alarm_type=3` |
| 温度 | `temp_filtered` 超出 `[temp_min, temp_max]`（默认 2.0 / 30.0）→ `alarm_type=1` |
| 湿度 | 默认阈值 0–100 不触发；保留 `alarm_type=2` 通道（宏 `APP_HUMI_MIN/MAX_DEFAULT`） |
| 优先级 | 撞击 4 > 倾倒 3 > 温度 1 > 湿度 2 > 无 0；ALARM 锁存，更高优先级新告警可刷新 `alarm_type` |
| 状态机 | 上电 `ARMED(0)`；告警 → `ALARM(1)`；NFC 口令或云 `cmd_lock_state=2` → `UNLOCKED(2)`；`UNLOCKED` 不再产生新告警 |
| 恢复布防 | KEY0(PA0) 连续按下 ≥2000ms，或云 `cmd_lock_state=0` → `ARMED`，清 `alarm_type`、重置滤波器与倾角计数 |
| LED | 暖白 PF9：ARMED 常亮 / ALARM 500ms 翻转 / UNLOCKED 灭；蓝色 PF10：仅 UNLOCKED 常亮 |
| 蜂鸣器 | ALARM：4kHz 50% 常鸣（`cmd_buzzer=0` 消音）；进入 UNLOCKED：响 100ms/停 100ms×2；`cmd_buzzer=1`：测试鸣叫 300ms |
| NFC | 轮询 NT3H 用户区 64 字节，命中 ASCII `UNLOCK:2026` → 解锁并清空标签（写空 NDEF：`03 00 FE` + 清零） |
| OLED | 128×64 分屏：左 Bloub 蓝云；右列 x=64..127 只显示 2 行 12 px 读数（居中在第 1、2 行槽）：`温度28.8` / `湿度25.1`，标签左对齐、数字右对齐到 x=127，同为 12 px 字号；不显示倾角或状态文字，报警由形象表达；配网页仍为 ASCII |

## 3. 接入 OpenHarmony v4.0-release 源码树

前提：已按教程解压源码并装好 `hb`、`arm-none-eabi-gcc`（产物目录 `out/`）。

```bash
cd <openharmony-v4.0-release>

# 1) 复制整个 firmware/ 为板级案例目录（目录名即 module_group 中的模块名）
cp -r <repo>/firmware device/board/newland/nlef407/example/C8_coldchain

# 2) 注册到 example/BUILD.gn 的 module_group（追加一行 "C8_coldchain",）
#    原文件：
#    module_group(module_name) {
#        modules = [
#            "A0_e_shell_list",
#            "B1_hello_world",
#            "C8_coldchain",      <-- 新增（放在 A0 之后，保证 isAutoRun 自动运行生效）
#        ]
#    }

# 3) 生成设备三元组（在 <repo> 根目录执行；不要手工把密钥写进仓库）
python tools/gen_device_config.py        # 由 cloud/aliyun_env.json 生成 firmware/device_triples.h
cp firmware/device_triples.h device/board/newland/nlef407/example/C8_coldchain/device_triples.h

# 4) 现场配置 Wi-Fi（或修改 device/.../C8_coldchain/include/app_config.h 后重新复制）
#    APP_WIFI_SSID / APP_WIFI_PASSWORD
```

> `BUILD.gn` 已对齐厂商 `nlef407` 约定（`module_name = get_path_info(rebase_path("."), "name")`、`kernel_module(module_name)`），`module_group` 只需写目录名 `C8_coldchain`。`app_main.c` 已同时注册 `coldchain`（`isAutoRun=1`）、`coldchain_debug`、`coldchain_net` 三个 e_shell 命令。
> 头文件路径由各模块 `config("public")` 经 `module_group` 统一导出；厂商 `oled / pahomqtt /
> lwip_adapter / wifi / hdf` 驱动已在该 `module_group` 内，无需额外 `deps`。

### 3.1 关于 `device_triples.h`

- `iot_mqtt.c` 在 `device_triples.h` 存在时优先包含它；不存在时回退 `device_triples.example.h`
  （占位值，仅保证可编译，串口会打印 `using placeholder example triples`，无法连云）。
- 生成文件包含 4 个宏：`ALIYUN_PRODUCT_KEY`、`ALIYUN_DEVICE_NAME`、`ALIYUN_DEVICE_SECRET`、`ALIYUN_REGION_ID`。
- **真实密钥禁止提交到 Git**（`firmware/device_triples.h` 已由 `tools/gen_device_config.py` 生成并加入根 `.gitignore`）。
- 重新生成后必须重新 `cp` 进源码树并 `hb build -f`（`hb build` 增量对新增头文件依赖可能不敏感）。

## 4. 编译、烧录

```bash
hb set                     # 选 mini → newland → nlef407
hb build -f                # 全量编译；首次约 1~2 分钟（教程实测 1:13）
# 产物：out/nlef407/nlef407/OHOS_Image.bin / OHOS_Image.hex
```

烧录：ST-LINK 连接 SWD → 打开 ST-LINK Utility → Target→Connect → Erase Chip → Program Verify
选择 `out/nlef407/nlef407/OHOS_Image.hex` → 烧录完成后板卡复位。

> 已在 WSL2 `/root/ohos/openharmony-v4.0-release`（搭配 `tools/toolchain/patches/` 补丁/shim）完成真实整机链接：
> **758/758 步，0 错，0 未定义符号**，产物已拷贝至 `tools/toolchain/out/`（`OHOS_Image.bin` `438,608 B` / 41.8% Flash、`OHOS_Image.hex` `1,233,613 B`，已 `.gitignore`，含真实 `device_triples.h`）。详表与复现步骤见 [`docs/TOOLCHAIN_SETUP.md`](../docs/TOOLCHAIN_SETUP.md)；
> 尚未进行 ST-LINK 烧录与现场验收。`firmware/algo` 与 `host_test` 另已在 Linux 云主机用 gcc 11.4.0 实跑通过（见 §6）。

## 5. 串口验收（COM7，115200 8N1）

打开串口助手（COM7、115200、8 位、无校验、1 停止位，**不要勾选 RTS/DTR 复位**），按复位键：

1. 上电日志应出现（`isAutoRun=1`）：
   ```text
   ========== coldchain monitor start ==========
   [coldchain/drv] init done: sht31=1 lis2dh12=1 nfc=1 pwm=1
   [coldchain/mon] init done, thresholds T[2.0,30.0] tilt<=35.0
   [coldchain/mon] task start: tick=50ms sample=500ms report=2000ms
   [coldchain/mqtt] wifi connecting ssid=... ...
   [coldchain/mqtt] wifi connected
   [coldchain/mqtt] connecting <pk>.iot-as-mqtt.<region>.aliyuncs.com:1883 ...
   [coldchain/mqtt] mqtt connected, subscribed /sys/<pk>/<dn>/thing/service/property/set
   [coldchain/mqtt] pub[...] {"id":"1","version":"1.0","params":{"temp_raw":..,"temp_filtered":..,"humidity":..,"tilt_angle":..,"accel_g":..,"lock_state":0,"alarm_type":0,"buzzer_on":0},"method":"thing.event.property.post"}
   ```
   之后每 2s 一条 `pub[...]` 日志。
2. 未自动运行（例如注册顺序变化）时，串口回车输入 `e` 查看列表，再输入 `e coldchain`。
3. **状态机验收**（无实物传感器时可用 `e coldchain_debug` 注入 10s 循环的演示数据：正常→高温→正常→撞击→正常→倾倒）：
   - 高温/撞击/倾倒出现 → 日志 `ARMED->ALARM type=...`，暖白 LED 500ms 闪烁，蜂鸣器 4kHz 长鸣，OLED 第 1 行 `STATE:ALARM`；
   - 手机把文本 `UNLOCK:2026` 写入 NFC 标签（NDEF 文本记录或裸文本均可）并贴近板载天线 → 日志 `unlock by NFC`、`UNLOCKED`，蜂鸣器响 100ms/停 100ms×2，暖白灭/蓝色亮，OLED `STATE:UNLOCK`；随后 `e coldchain_net` 可看到 `state=2 alarm=0`；
   - 长按 KEY0 ≥2s → 日志 `KEY0 long press (2000ms) -> rearm`，回到 `ARMED`（暖白常亮，蓝灯灭）；
   - 串口 `e coldchain_net` 打印当前状态并可立即触发一次上报；`e coldchain_debug` 开关演示注入。
4. **云端下发验收**（阿里云物联网平台在线调试 → 属性设置，或 `cloud/` 服务的 API）：
   - `cmd_lock_state=2` → 设备解锁并回 `set_reply`（主题不超 63 字节时）；
   - `cmd_lock_state=0` → 设备恢复布防；
   - `cmd_buzzer=0` → ALARM 中静音（`buzzer_on` 变 0 并立即上报）；`cmd_buzzer=1` → 测试鸣叫 300ms；
   - `temp_max=5.0` → 阈值更新，下次采样生效（`temp_filtered > 5` 触发 `alarm_type=1`）；非法值（如下限 ≥ 上限）被拒绝并打印 `rejected`。
5. **物模型上报字段**（严格对应 `docs/API_CONTRACT.md`）：
   `temp_raw, temp_filtered, humidity, tilt_angle, accel_g, lock_state, alarm_type, buzzer_on`。

## 6. 算法一致性验证（本机可复现）

Python 参考实现（生成用例表）：

```bash
python tools/algo_ref.py --out firmware/host_test/expected_cases.md
```

C 主机自检（任一带 C99 编译器的环境；本机 Windows 无 C 编译器，已在 Ubuntu 22.04 + gcc 11.4.0 云主机实跑）：

```bash
cd firmware/host_test
gcc -std=c99 -Wall -Wextra -O0 -I../algo test_algo.c ../algo/algo_core.c ../algo/aliyun_auth.c -lm -o test_algo
./test_algo
# ==== SUMMARY: PASS=88 FAIL=0 ====
```

实测输出已附在 `firmware/host_test/expected_cases.md` 第 6 节；C 与 Python 在 1e-5（角度 1e-3）
容差内数值一致，SHA-256 / HMAC-SHA256 与 Python `hashlib/hmac` 逐字节一致。

## 7. 已知限制与排查

| 现象/限制 | 说明与处理 |
|---|---|
| 主题超长 `topic ... too long` | 厂商 `mqtt_api.h` 的 `MQTT_PUB_TOPIC_SIZE/MQTT_SUB_TOPIC_SIZE` 仅 64 字节；`5+1+1+1+32+len(pk)+len(dn) <= 63`。缩短 DeviceName（≤12）或把这两个宏改 128 后重编厂商 `pahomqtt` |
| 编译报 `wifi_sta_app.h: unknown type name 'voids'` | 厂商头文件 `wifi_sta_app.h` L19（`WifiStaDisconnect(voids)`）拼写错误；**不要 include `wifi_sta_app.h`**，`iot_mqtt.c` 已自行 `extern` 声明 `WifiStaConnect` |
| `sht31=0` / `lis2dh12=0` | 检查 I2C1(PB8/PB9) 上拉、器件地址宏（0x44 / 0x19）、`hdf.hcs` 是否启用 i2c1；日志会打印 WHO_AM_I 实际值 |
| `nfc=0` | 确认 NT3H 地址宏 `APP_NFC_I2C_ADDR=0x55` 与实物丝印；NFC 仅在检测到 `UNLOCK:2026` 时才会写 EEPROM |
| MQTT 连不上 | 检查 `device_triples.h` 是否生成并复制、Wi-Fi 是否能上网（ESP-12F 仅 2.4GHz）、阿里云产品是否已发布物模型/设备是否启用；串口会打印 `MqttApiConnect failed ret=...` |
| 上报解析失败 | 确认产品已定义属性标识符 `temp_raw/temp_filtered/humidity/tilt_angle/accel_g/lock_state/alarm_type/buzzer_on`（与契约一致），否则平台会丢弃未定义字段 |
| `isAutoRun` 未生效 | 只有非链表首节点才自动运行；确保 `C8_coldchain` 在 `A0_e_shell_list` 之后注册，或手动 `e coldchain` |
| 浮点打印为空/异常 | `snprintf %.1f` 依赖 newlib 浮点 printf；厂商案例已使用 `%.2f`，如裁剪链接需保留 `-u _printf_float`（厂商工程默认已配置） |
| ST-LINK 烧录与现场验收待执行 | 固件已修复 `coldchain_debug`/`coldchain_net` 注册、`sensor_drv.c:384` `%ld`、`iot_mqtt.c` `copy_checked` 防截断与 `BUILD.gn` `kernel_module(module_name)`；本机 xPack `arm-none-eabi-gcc 14.2.1` 严格 `-Wall -Wextra -Werror -DHDF_STUB_STRICT_FORMAT` 全 6 个 `.c` **0 错 0 警**；WSL2 `/root/ohos/openharmony-v4.0-release` 已完成 758/758 步真实整机链接（`tools/toolchain/out/OHOS_Image.{bin,hex}`，0 未定义符号，详见 `docs/TOOLCHAIN_SETUP.md`） |
