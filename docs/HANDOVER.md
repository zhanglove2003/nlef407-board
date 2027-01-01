# 交接报告：智能冷链 / 精密物品运输监测仪

生成时间：2026-12-28　状态：端-云-Web 代码、云端配置、AMQP 5671 真连、固件严格检查与 **真实 STM32F407ZGT6 `OHOS_Image.bin/.hex` 整机链接**均已完成；剩余工作为“ST-LINK 烧录 + 现场验收 A1–A7/B1–B7 + RAM 旧 AK `…69Rj` 确认禁用”。

## 1. 一句话现状

- **设备端固件**（`firmware/`）：已完成 3 项编译/注册修复（`coldchain_debug`/`coldchain_net` 注册、`sensor_drv.c:384` `%ld`、`iot_mqtt.c` `copy_checked`、`BUILD.gn` 对齐 `kernel_module(module_name)`），xPack `arm-none-eabi-gcc 14.2.1` 严格 `-Werror` 全 6 个 `.c` **0 错 0 警**；已在 WSL2 `/root/ohos/openharmony-v4.0-release` 完成真实整机链接（**758/758 步，0 错，0 未定义符号**），产出 `tools/toolchain/out/OHOS_Image.bin`（`438,608 B`，41.8% Flash）与 `OHOS_Image.hex`（`1,233,613 B`，已编译入真实 `device_triples.h`，已 `.gitignore`），详见 `docs/TOOLCHAIN_SETUP.md`。**尚未**做 ST-LINK 烧录与现场验收。
- **服务器后端**（`server/`）：FastAPI + SQLite + WS + 仿真器全部实测通过；阿里云 OpenAPI 签名已用真实凭据验证（返回业务错误而非签名错误）；**AMQP 5671 真实消费已于 2026-12-28 在远程 Linux（`korea`）验证通过**（修复 `username` 末尾 `|` 与 `heartbeat=90` 两个协议 bug 后，TLSv1.3 + SASL + receiver attach 均成功，见 `server/README.md`）。
- **Web 上位机**（`web/index.html`）：Vue3 + ECharts 单文件页面（依赖已本地化到 `web/vendor/`），已用 ego-browser 连真实后端跑通，`pageErrors=[]`，截图见 `docs/screenshots/`。
- **阿里云 IoT**（`cloud/`）：产品、13 个物模型属性、设备、AMQP 消费组、RAM 子账号 AccessKey 全部创建并 API 校验通过；三元组已写入 `cloud/aliyun_env.json`，并已生成 `firmware/device_triples.h`。

## 2. 已完成的验证（带证据）

| 项 | 结果 | 证据所在 |
|---|---|---|
| 固件纯算法 + SHA256/HMAC（gcc 11.4.0 主机实跑） | `PASS=88 FAIL=0` | `firmware/host_test/expected_cases.md` §6 |
| Python 参考实现与 C 数值一致 | 逐项无差异 | `tools/algo_ref.py`、`firmware/host_test/expected_cases.md` §1–5 |
| 固件全部 .c 语法/类型检查（厂商头文件 stub，`-Werror`） | 0 错 0 警 | `firmware/stubs/`、`tools/toolchain/verify/` |
| 固件 ARM 严格检查（xPack `14.2.1`，`-Werror -DHDF_STUB_STRICT_FORMAT`） | 6 个 `.c` 全部 **0 错 0 警**（`verify/iot_mqtt.o` 验证后已删） | `firmware/app_main.c`、`sensor_drv.c`、`iot_mqtt.c`、`BUILD.gn` |
| 真实整机链接 `OHOS_Image`（WSL2 `/root/ohos/openharmony-v4.0-release`） | **758/758 步，0 错，0 未定义符号**；`bin=438,608 B`（41.8% Flash）、`hex=1,233,613 B`；`text=435,356 data=3,196 bss=110,660`；`ColdChainReg` 紧随 `EShellCmdReg`，含真实 `device_triples.h` | `tools/toolchain/out/`（gitignored）、`tools/toolchain/patches/`、`docs/TOOLCHAIN_SETUP.md` |
| 后端接口 `health/history/alarms/control`+400 校验+WS | 全通过 | `server/README.md` 实测章节 |
| 后端 AMQP 5671 真实连接（`korea` Debian 12 / `python3-qpid-proton 0.37.0`） | TLSv1.3 + SASL + receiver attach 通过（`opened=true, receiver_attached=true, errors=[]`），修复末尾 `|` 与 `heartbeat=90` | `server/README.md`、`server/aliyun_iot.py` |
| 后端控制下发真实签名 | 端点返回 `iot.messagebroker.HALFCONN`（业务错误），错误签名对照返回 `SignatureDoesNotMatch` | `server/selftest_cloud.py`、`server/README.md` |
| 前端真实后端 E2E（曲线滚动 / 远程解锁 / 消音 / 日志追加） | 通过，`pageErrors=[]` | `docs/screenshots/final_e2e_backend.png` |
| 阿里云控制台配置 | `QueryProduct`/`QueryThingModel`(13 属性)/`QueryDeviceDetail`/`QueryConsumerGroupList` 均 `Success=true` | `cloud/ALIYUN_SETUP.md`、`cloud/thing_model.json` |

## 3. 目录与角色归属

| 路径 | 谁产出 | 说明 |
|---|---|---|
| `firmware/` | firmware-dev | `sensor_drv.c/h`（SHT31 0x44 / LIS2DH12 0x19 / NT3H NFC 0x55 / PWM1-PF8 4kHz / 暖白 PF9 / 蓝灯 PF10 / KEY0 PA0 / OLED）、`app_monitor.c/h`、`iot_mqtt.c/h`、`algo/`、`include/app_config.h`、`host_test/`、`device_triples.h`(生成物)、`README.md` |
| `docs/HARDWARE_CONSTRAINTS.md` | firmware-dev | 从 `资料/` 提取的板级事实（I2C1、HDF 资源号、串口工具链流程） |
| `server/` | backend-dev | `main.py`、`db.py`、`pipeline.py`、`aliyun_iot.py`、`simulator.py`、`selftest_cloud.py`、`requirements.txt`、`.env.example`、`README.md` |
| `web/` | frontend-dev | `index.html` + `vendor/vue.global.prod.js` + `vendor/echarts.min.js` |
| `cloud/` | cloud-dev | `aliyun_env.json`(含密钥)、`aliyun_env.example.json`、`thing_model.json`、`ALIYUN_SETUP.md`、`screenshots/` |
| `tools/` | firmware-dev / lead / toolchain-dev | `algo_ref.py`、`gen_device_config.py`、`toolchain/`（xPack `14.2.1` 工具链、`patches/` 7 份补丁与 shim、`out/OHOS_Image.{,bin,hex,map}`；已 `.gitignore`，`downloads/` 旧 13.3.1 包已删） |
| `docs/` | lead | `API_CONTRACT.md`、`TODO.md`、`ACCEPTANCE.md`、`HARDWARE_CONSTRAINTS.md`、本报告 |

## 4. 云平台已有配置（不要外传）

- regionId `cn-shanghai`；实例：新版公共实例 `iot-06z00hqfmjy48dl`（`iotInstanceId` 必填，否则 `QueryProduct` 报 `iot.prod.NotExistedProduct`）
- 产品 `智能冷链运输监测仪`，ProductKey `k1i59vmknRQ`，直连设备 / Alink JSON；物模型已发布版本 `1798420914035`，8 上报属性 `READ_ONLY` + 5 下发属性 `READ_WRITE`
- 设备 `coldchain01`（状态 `UNACTIVE`，首次联网自动激活）；三元组已入 `cloud/aliyun_env.json` 并生成 `firmware/device_triples.h`
- AMQP：`iot-06z00hqfmjy48dl.amqp.iothub.aliyuncs.com:5671`，消费组 `coldchain_sub`（`consumerGroupId=dIe9a6neAkNgNpVlNYb6000100`），已订阅设备上报消息与状态变化通知，`clientId=coldchain_backend_01`
- AccessKey：RAM 用户 `coldchain_backend`（已授 `AliyunIOTFullAccess`），主账号 UID `1801092678791529`

## 5. 尚未完成（交接清单）

### 5.1 已收尾验证（2026-12-28）
1. **backend-dev / `amqp-check` — 真实 AMQP 实连（`korea` 主机）**：✅ **通过**。在 `korea`（Debian 12 / `python3-qpid-proton 0.37.0`）实测 TLSv1.3 + SASL + receiver attach 通过；修复 `server/aliyun_iot.py` 中 `username` 缺末尾 `|` 与 `heartbeat=30`（触发 9601 错误，改为 `90`）两个真实协议 bug；已更新 `server/README.md`，删除远端 `/root/coldchain_amqp`、`/root/coldchain_build` 及本地 `server/data/_proto_probe2.py`（`server/probe_amqp.py` 保留并修复 `on_timer_task`）。
2. **toolchain-eval + `fw-fix` — BSP 评估、固件修复与真实整机链接**：✅ **通过**。确认 `资料/3. 系统源码/openharmony-v4.0-release.tar.gz` 含完整新大陆 `nlef407` BSP；修复 `app_main.c`（注册 `coldchain_debug`/`coldchain_net`）、`sensor_drv.c:384`（`%ld`）、`iot_mqtt.c`（`copy_checked` 防截断）、`BUILD.gn`（`kernel_module(module_name)`）；在 WSL2 `/root/ohos/openharmony-v4.0-release`（配套 `tools/toolchain/patches/` 补丁/shim）完成 **758/758 步**整机链接，产出 `tools/toolchain/out/OHOS_Image.bin`（`438,608 B`，41.8% Flash）与 `OHOS_Image.hex`（`1,233,613 B`，0 未定义符号，已编入真实 `device_triples.h`）。详表见 `docs/TOOLCHAIN_SETUP.md`。

### 5.2 必须在现场完成
3. 使用 ST-LINK Utility 烧录 `tools/toolchain/out/OHOS_Image.hex` 到开发板并复位（步骤见 `firmware/README.md` §4）。
4. 单机验收 A1–A7：COM7 115200 串口日志、哈气升温报警、倾斜 >35° 持续 1.5s 才报倾倒、拍击撞击、手机 NFC 写 `UNLOCK:2026` 解锁并清空标签、长按 KEY0 2s 重新布防（见 `docs/ACCEPTANCE.md`）。
5. 云端验收 B1–B7：控制台设备显示在线、物模型数据 2s 刷新、属性下发 `cmd_lock_state/cmd_buzzer/temp_max` 2s 内生效。

### 5.3 建议收尾的小事
6. RAM 用户 `coldchain_backend` 下有 **2 把启用中的 AccessKey**（旧 `LTAI…69Rj`、当前使用 `LTAI…eE5V`）：`ego-browser` 任务空间 `"aliyun-ram-cleanup"` 已打开 `…69Rj` 的禁用确认弹窗，当前由用户接管，**待用户点击确认禁用**（切勿误禁 `…eE5V`）。
7. 部署到个人服务器时：Linux 主机需 `pip install python-qpid-proton`（Windows 无 wheel），`uvicorn main:app --host 0.0.0.0 --port 8000 --workers 1`（WS 广播为单进程内存态，勿开多 worker）；需放行 8000 端口。
8. 若 DeviceName 想更长：厂商 `mqtt_api.h` 主题缓冲区仅 64 字节（`MQTT_PUB_TOPIC_SIZE/MQTT_SUB_TOPIC_SIZE`），当前 `k1i59vmknRQ`+`coldchain01` 可容纳；改动需同步改宏为 128 重编。
9. 已清理临时文件：根目录 58 项 pip/sqlite 临时 debris（16.23 MiB）、`tools/toolchain/_tmp/`、`tools/toolchain/verify/tmp/` 与 `verify/iot_mqtt.o`（曾含编译期 `deviceSecret`）、`tools/toolchain/downloads/`（旧 xPack 13.3.1 包，265.56 MiB）、`korea:/root/coldchain_build`、`server/data/_verify.db-journal`、`cloud/screenshots/*.txt`（19 个历史 DOM 快照；`docs/screenshots/` 无 `.txt`）。`server/data/coldchain.db` 保留供本地演示（已在 `.gitignore`）。
10. 密钥文件 `cloud/aliyun_env.json`、`firmware/device_triples.h`、`server/.env` 及 `tools/toolchain/` 构建/下载产物（含嵌入 `deviceSecret` 的 `tools/toolchain/out/` 与 `verify/*.o`）均已在 `.gitignore` 中忽略，切勿提交到任何 Git 仓库或发到聊天/截图里。独立全仓扫描（排除上述忽略路径）结果：**`0` 处泄漏**。

## 6. 本地怎么跑（无需云与开发板）

```powershell
cd E:\Aiproject\鸿蒙单片机\server
& 'C:\Program Files\PyManager\python.exe' -m venv venv                       # 若未创建
.\venv\Scripts\python.exe -m pip install -r requirements.txt -i https://pypi.tuna.tsinghua.edu.cn/simple
$env:SIMULATOR='1'; .\venv\Scripts\python.exe main.py --port 8000
# 浏览器：http://127.0.0.1:8000/            （真实后端 + 仿真设备）
# 纯前端离线演示：http://127.0.0.1:8000/index.html?demo=1
```

没有云凭据或没装 qpid-proton 时后端会自动回退 simulator，`/api/health` 的 `simulator` 字段可见；`GET /api/health` 若 `amqp_connected=true` 说明已接上真实云端。

## 7. 关键接口与算法约定（详见 docs/API_CONTRACT.md）

- 上报属性：`temp_raw, temp_filtered, humidity, tilt_angle, accel_g, lock_state, alarm_type, buzzer_on`
- 下发属性：`cmd_lock_state(0/2), cmd_buzzer(0/1), temp_max, temp_min, tilt_max`；默认 2.0 / 30.0 / 35.0
- `lock_state`：0 ARMED / 1 ALARM / 2 UNLOCKED；`alarm_type`：0 无 / 1 温度 / 2 湿度 / 3 倾倒 / 4 撞击
- 算法：N=5 滑动平均（raw 与 filtered 双报，前端同图对比）；`a_total=√(ax²+ay²+az²)`，>2.2g 或 <0.3g 判撞击；`pitch=atan2(ax,√(ay²+az²))`、`roll=atan2(ay,√(ax²+az²))`，`tilt=max(|pitch|,|roll|)`，连续 3 次（1.5s）越界才判倾倒
- 状态机：上电 `ARMED`（暖白常亮）；告警 → `ALARM`（暖白 500ms 闪 + 4kHz 蜂鸣）；NFC/云解锁 → `UNLOCKED`（短鸣 100ms×2、蓝灯亮、不再产生新告警）；KEY0 长按 ≥2s 或云 `cmd_lock_state=0` 重新布防
- NFC 口令：ASCII `UNLOCK:2026`；命中后清空标签

## 8. 已知风险

| 风险 | 说明 |
|---|---|
| `OHOS_Image` 含 `deviceSecret` | `tools/toolchain/out/OHOS_Image{,.bin,.hex,.map}` 编入了真实设备三元组；已在 `.gitignore` 忽略，切勿提交/外传 |
| HDF 头文件签名差异 | 固件是按厂商真实头文件字段写的 stub 通过编译；源码树内首次 `hb build` 若报接口签名差异，按 `firmware/README.md` §7 排查 |
| Windows 无 qpid-proton | 本机只能跑仿真模式；真实 AMQP 必须部署到 Linux |
| `api.iot.<region>.aliyuncs.com` 在本机网络 TLS 被中断 | `aliyun_iot.py` 已内置回退到 `iot.<region>.aliyuncs.com`（本机实测可用） |
| `iotInstanceId` | 新版公共实例所有 OpenAPI 都要带，env 已填 `iot-06z00hqfmjy48dl` |
| 端口 8000 | 目前已无监听进程；若要演示请按 §6 启动 |

## 9. 关键文件索引

- 根说明：[README.md](<E:\Aiproject\鸿蒙单片机\README.md>)
- 契约：[docs/API_CONTRACT.md](<E:\Aiproject\鸿蒙单片机\docs\API_CONTRACT.md>)
- 硬件事实：[docs/HARDWARE_CONSTRAINTS.md](<E:\Aiproject\鸿蒙单片机\docs\HARDWARE_CONSTRAINTS.md>)
- 验收清单：[docs/ACCEPTANCE.md](<E:\Aiproject\鸿蒙单片机\docs\ACCEPTANCE.md>)
- 进度清单：[docs/TODO.md](<E:\Aiproject\鸿蒙单片机\docs\TODO.md>)
- 固件接入与烧录：[firmware/README.md](<E:\Aiproject\鸿蒙单片机\firmware\README.md>)
- 后端启动与实测：[server/README.md](<E:\Aiproject\鸿蒙单片机\server\README.md>)
- 云端配置路径：[cloud/ALIYUN_SETUP.md](<E:\Aiproject\鸿蒙单片机\cloud\ALIYUN_SETUP.md>)
- 界面截图：`docs/screenshots/`（`web_ui.png` 演示态、`web_ui_alarm.png` 报警态、`final_e2e_backend.png` 真实后端联调态）
- 工具链评估与补丁：[docs/TOOLCHAIN_SETUP.md](<E:\Aiproject\鸿蒙单片机\docs\TOOLCHAIN_SETUP.md>)、`tools/toolchain/patches/`
- 烧录镜像产物：`tools/toolchain/out/OHOS_Image.hex`（`1,233,613 B`，gitignored；含真实 `deviceSecret` 勿外传）
- 工具链：[tools/toolchain/arm-none-eabi-gcc/](<E:\Aiproject\鸿蒙单片机\tools\toolchain\arm-none-eabi-gcc>)（xPack `14.2.1`，Windows）
