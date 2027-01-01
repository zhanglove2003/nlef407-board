# 项目进度 TODO（智能冷链运输监测仪）

> 根目录：`E:\Aiproject\鸿蒙单片机`　最后更新：2026-12-28（端/云/Web、AMQP 5671 真连、真实 `OHOS_Image.bin/.hex` 整机链接与清理均已完成；待 ST-LINK 烧录、现场验收与 RAM 旧 AK 确认禁用）
> 接口/字段契约见 [API_CONTRACT.md](<E:\Aiproject\鸿蒙单片机\docs\API_CONTRACT.md>)，任何字段改动需先改契约再改两端。

## 0. 总览

| 模块 | 归属 | 进度 | 状态 |
|---|---|---|---|
| A 设备端固件（LiteOS-M / C） | firmware-dev / fw-fix / toolchain-eval | 源码 + `PASS=88` + 严格 `-Werror` 0 警 + 真实 `OHOS_Image.bin/.hex`（758/758 步） | 🟢 完成（待 ST-LINK 烧录） |
| B 服务器后端（FastAPI + SQLite + AMQP） | backend-dev | 接口 + `korea` AMQP 5671 真连全部通过 | 🟢 完成 |
| C Web 上位机（单文件 Vue3 + ECharts） | frontend-dev | ego-browser 实测 demo + 真实后端通过 | 🟢 完成 |
| D 阿里云 IoT 控制台配置 | cloud-dev | 产品/13 物模型/设备/AMQP 消费组/RAM AK 全部创建并校验 | 🟢 完成（待旧 AK `…69Rj` 确认禁用 + 设备联网） |
| E 集成与联调验收 | lead | 契约/三元组/E2E 仿真/清理/`OHOS_Image` 整机链接完成；待真机验收 | 🟡 待真机烧录验收 |

## A. 设备端固件 firmware/

- [x] 从 `资料/` 提取硬件事实（引脚分配表 / 硬件参数 / 原理图 / 实验教程）→ `docs/HARDWARE_CONSTRAINTS.md`（已产出）
- [x] `sensor_drv.c/h`：SHT31 温湿度、LIS2DH12 三轴、NFC Type2 标签读取与口令 `UNLOCK:2026`、蜂鸣器 PF8 PWM 4kHz、暖白 LED、OLED 多行刷新
- [x] `app_monitor.c/h`：N=5 滑动平均、合加速度、pitch/roll → tilt_angle、撞击(>2.2g / <0.3g)、倾斜连续 3 次越界、三态状态机（ARMED/ALARM/UNLOCKED）
- [x] `iot_mqtt.c/h`：Aliyun Alink MQTT（HMAC-SHA256 鉴权）、2s 周期 + 状态变化即时上报、订阅 property/set 并更新阈值与状态
- [x] `algo/algo_core.c/h` + `host_test/test_algo.c` 主机侧自检；`tools/algo_ref.py` 数值对照
- [x] `device_triples.example.h` 模板、`BUILD.gn`、`app_main.c`
- [x] `firmware/README.md`（接入 OpenHarmony v4.0-release 源码树 / hb build / 烧录 / COM7 验收）
- [x] `firmware/device_triples.h` 已由 `tools/gen_device_config.py` 依据 `cloud/aliyun_env.json` 生成（已 `.gitignore`）
- [x] 固件严格检查与厂商约定修复（`app_main.c` 注册 `coldchain_debug`/`coldchain_net`、`sensor_drv.c:384` `%ld`、`iot_mqtt.c` `copy_checked` 防截断、`BUILD.gn` 对齐 `kernel_module(module_name)`），xPack `arm-none-eabi-gcc 14.2.1` `-Wall -Wextra -Werror -DHDF_STUB_STRICT_FORMAT` 全 6 个 `.c` **0 错 0 警**
- [x] WSL2 `/root/ohos/openharmony-v4.0-release` 真实整机链接通过（**758/758 步，0 错，0 未定义符号**），已编译入真实 `device_triples.h`，产出 `tools/toolchain/out/OHOS_Image.bin`（`438,608 B` / `428.33 KiB`，41.8% Flash）与 `OHOS_Image.hex`（`1,233,613 B`，已 `.gitignore`，详见 `docs/TOOLCHAIN_SETUP.md`）
- [ ] ST-LINK 烧录 `tools/toolchain/out/OHOS_Image.hex`
- [ ] 实机验收：COM7 115200 打印温湿度/加速度；哈气升温、倾斜触发蜂鸣；NFC 写 `UNLOCK:2026` 后短鸣 2 声 + LED 常亮 + OLED 已解锁

## B. 服务器后端 server/

- [x] `db.py`：SQLite `telemetry` / `alarm_logs` 表与索引
- [x] `aliyun_iot.py`：AMQP 服务端订阅消费端（qpid-proton，SASL hmacsha1 鉴权）+ SetDeviceProperty（自实现 POP 签名）+ 断线重连
- [x] `main.py`：`/api/health`、`/api/history`、`/api/alarms`、`/api/control`、`/ws/realtime`、托管 `web/`
- [x] `simulator.py` + `pipeline.py`：`SIMULATOR=1` 本地仿真数据走同一入库/广播管道
- [x] `requirements.txt` / `.env.example` / `README.md` 定稿（qpid-proton 在 Windows 为可选导入的说明）
- [x] 实测证据：`/api/health`、`/api/history`、`/api/alarms`、`/api/control`（含非法值 400）、`/ws/realtime` 收到 snapshot/telemetry
- [x] 清理 `server/` 下 pip 临时文件（`tmp*`、`pip-unpack-*`）
- [x] 真实 AMQP 5671 连接验证（`korea` Debian 12 + `python3-qpid-proton 0.37.0`，TLSv1.3，修复 `username` 末尾 `|` 与 `heartbeat=90` 后连接与 receiver attach 通过，见 `server/README.md`）
- [ ] 真实设备端到端联调（`coldchain01` 仍为 `UNACTIVE`，待开发板联网）

## C. Web 上位机 web/

- [x] `index.html` 单文件页面（74KB）+ `vendor/vue.global.prod.js` + `vendor/echarts.min.js` 本地化
- [x] 顶部状态栏（在线判定、lock_state 徽章、报警横幅）、数据卡片、原始/滤波双曲线图、远程控制区、日志表格、WS 断线重连
- [x] `?demo=1` 离线演示模式
- [x] 截图：`docs/screenshots/web_ui.png`、`web_ui_real.png`、`web_ui_real_full.png`、`web_ui_real_control.png`、`web_ui_alarm.png`、`web_ui_backend.png`、`final_e2e_backend.png`
- [x] 与真实后端联调确认（demo 与真实数据切换、控制按钮返回体渲染，`pageErrors=[]`）

## D. 阿里云 IoT 云平台 cloud/

- [x] ego-browser 登录态确认（用户已手动登录）
- [x] `cloud/aliyun_env.json` 字段骨架、`aliyun_env.example.json`、`.gitignore`、`ALIYUN_SETUP.md`
- [x] 创建产品（直连设备 / ICA 物模型，ProductKey `k1i59vmknRQ`）
- [x] 配置并发布 13 个物模型属性：`temp_raw, temp_filtered, humidity, tilt_angle, accel_g, lock_state, alarm_type, buzzer_on, cmd_lock_state, cmd_buzzer, temp_max, temp_min, tilt_max`
- [x] 导出 `cloud/thing_model.json`
- [x] 创建设备 `coldchain01`，三元组写入 `cloud/aliyun_env.json`
- [x] 创建 AMQP 消费组，填写 `amqpHost/amqpPort/consumerGroupId`，订阅 `property/post` 与状态变化通知
- [x] AccessKey（AK/SK）填写 `accessKeyId/accessKeySecret/uid/regionId`
- [ ] RAM 旧 AccessKey `LTAI…69Rj` 禁用确认（`ego-browser` 弹窗已打开，待用户确认禁用或交回控制权；当前启用键 `…eE5V` 保留）
- [ ] 控制台验收：设备在线 + 物模型数据实时刷新（需实机联网后）

## E. 集成与验收（lead）

- [x] `docs/ACCEPTANCE.md`：第 8 章三条验收标准逐条对应命令/现象

- [x] 冻结接口契约 `docs/API_CONTRACT.md`
- [x] `tools/gen_device_config.py`（cloud/aliyun_env.json → firmware/device_triples.h）
- [x] 生成 `firmware/device_triples.h` 并核对固件字段与契约一致
- [x] 端到端联调：`SIMULATOR=1` 起后端 → ego-browser 打开 `http://127.0.0.1:8000` → 曲线滚动、按钮下发、日志追加全部正常（`docs/screenshots/final_e2e_backend.png`）
- [x] 根 `README.md`：一键启动、目录说明、上云步骤、验证状态
- [x] 清理根目录 58 项 pip/sqlite 临时文件、含 `deviceSecret` 的编译中间产物（`tools/toolchain/_tmp/`、`verify/tmp/`、`verify/iot_mqtt.o`）、未使用的 `tools/toolchain/downloads/`（xPack `13.3.1` 压缩包，265.56 MiB）、`korea:/root/coldchain_build`、`server/data/_verify.db-journal`、`cloud/screenshots/*.txt`；`tools/toolchain/out/` 已加入 `.gitignore`

## 当前阻塞

1. **实机烧录与现场联调**：`OHOS_Image.bin/.hex` 已在 WSL2 构建完成并校验符号，需使用 ST-LINK 烧录至开发板、接 `COM7` 并联网，完成 `coldchain01` 在线、物模型刷新与 NFC 签收（A1–A7、B1–B7）。
2. **RAM 旧 AK `…69Rj` 禁用确认**：`ego-browser` 任务空间 `"aliyun-ram-cleanup"` 已定位并弹出禁用确认框，当前由用户接管浏览器，待确认。
3. **Windows 无 qpid-proton wheel**：本机仅能跑 `SIMULATOR=1`；真实 AMQP 5671 已在 Linux（`korea`）实测通过。

## 更新约定

每完成一项把 `- [ ]` 改为 `- [x]`，并在总览表里同步进度；新增待办按 `[模块字母] 描述` 追加到对应小节；阻塞项写入“当前阻塞”。