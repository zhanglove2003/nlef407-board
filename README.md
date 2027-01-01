# 智能冷链 / 精密物品运输监测仪（OpenHarmony + 阿里云 IoT + Web 上位机）

NOH-MI（STM32F407ZGT6，OpenHarmony 轻量系统 LiteOS-M）端 → 阿里云物联网平台 → 个人服务器（FastAPI + SQLite）→ 浏览器实时监控的端-云-Web 闭环。

## 目录

| 路径 | 内容 |
|---|---|
| [firmware/](<E:\Aiproject\鸿蒙单片机\firmware>) | 设备端固件源码（C）：`sensor_drv` SHT31/LIS2DH12/NFC/蜂鸣器/LED/OLED、`app_monitor` 滤波+倾角+撞击+三态状态机、`iot_mqtt` 阿里云 Alink MQTT、`algo/` 纯算法与 SHA256 鉴权、`host_test/` 主机自检 |
| [server/](<E:\Aiproject\鸿蒙单片机\server>) | FastAPI 后端：`db.py` SQLite、`aliyun_iot.py` AMQP 消费 + SetDeviceProperty、`pipeline.py` 入库/事件/广播、`simulator.py` 无云仿真、`main.py` HTTP+WS 并托管前端 |
| [web/](<E:\Aiproject\鸿蒙单片机\web>) | 单文件上位机 `index.html`（Vue 3 + ECharts，本地 vendor），含 `?demo=1` 离线演示 |
| [cloud/](<E:\Aiproject\鸿蒙单片机\cloud>) | 阿里云控制台配置产物：`aliyun_env.json`（密钥，不入库）、`aliyun_env.example.json`、`thing_model.json`、`ALIYUN_SETUP.md` |
| [docs/](<E:\Aiproject\鸿蒙单片机\docs>) | [API_CONTRACT.md](<E:\Aiproject\鸿蒙单片机\docs\API_CONTRACT.md>) 接口/物模型契约、[HARDWARE_CONSTRAINTS.md](<E:\Aiproject\鸿蒙单片机\docs\HARDWARE_CONSTRAINTS.md>) 硬件事实、[ACCEPTANCE.md](<E:\Aiproject\鸿蒙单片机\docs\ACCEPTANCE.md>) 验收清单、[TODO.md](<E:\Aiproject\鸿蒙单片机\docs\TODO.md>) 进度、`screenshots/` |
| [tools/](<E:\Aiproject\鸿蒙单片机\tools>) | `gen_device_config.py`（三元组 → `firmware/device_triples.h`）、`algo_ref.py`（算法公式 Python 参考） |
| `资料/` | 厂商原始资料（驱动、芯片手册、原理图、引脚表、OpenHarmony v4.0-release 源码），只读 |

## 快速开始（离线演示，无需云与开发板）

```powershell
cd E:\Aiproject\鸿蒙单片机\server
& 'C:\Program Files\PyManager\python.exe' -m venv venv
.\venv\Scripts\python.exe -m pip install -r requirements.txt -i https://pypi.tuna.tsinghua.edu.cn/simple
$env:SIMULATOR='1'; .\venv\Scripts\python.exe main.py --port 8000
# 浏览器打开 http://127.0.0.1:8000/ ；纯前端离线演示：http://127.0.0.1:8000/index.html?demo=1
```

无云凭据时后端自动回退 simulator（`/api/health` 的 `simulator:true`），每 500ms 一条仿真遥测并经同一入库/广播管道推给前端。

## 上云步骤

1. 按 [cloud/ALIYUN_SETUP.md](<E:\Aiproject\鸿蒙单片机\cloud\ALIYUN_SETUP.md>) 在阿里云 IoT 控制台确认产品、13 个物模型属性、设备与 AMQP 消费组；凭据写入 `cloud/aliyun_env.json`（字段见 [API_CONTRACT.md](<E:\Aiproject\鸿蒙单片机\docs\API_CONTRACT.md>)）。
2. `python tools/gen_device_config.py` 生成 `firmware/device_triples.h`，复制进固件工程目录（不要提交到版本库）。
3. 服务器侧安装 `qpid-proton`（Linux，Windows 无 wheel）后直接 `uvicorn main:app --host 0.0.0.0 --port 8000 --workers 1`，`/api/health` 应显示 `amqp_connected:true`。
4. 固件按 [firmware/README.md](<E:\Aiproject\鸿蒙单片机\firmware\README.md>) 接入 OpenHarmony v4.0-release：`cp -r firmware device/board/newland/nlef407/example/C8_coldchain` → 在 `module_group` 追加 `C8_coldchain` → `hb set`（mini→newland→nlef407）→ `hb build -f` → ST-LINK Utility 烧录 `out/nlef407/nlef407/OHOS_Image.hex`。

## 接口摘要（详细见 docs/API_CONTRACT.md）

- `GET /api/health`、`GET /api/history?limit=50`（升序）、`GET /api/alarms?limit=100`（倒序）
- `POST /api/control`：`cmd_lock_state`(0/2)、`cmd_buzzer`(0/1)、`temp_max`、`temp_min`、`tilt_max`，非法值 400
- `WS /ws/realtime`：`snapshot` / `telemetry` / `alarm` 三类帧
- 物模型上报：`temp_raw, temp_filtered, humidity, tilt_angle, accel_g, lock_state, alarm_type, buzzer_on`；下发：`cmd_lock_state, cmd_buzzer, temp_max, temp_min, tilt_max`

## 算法要点

- 温度 N=5 滑动平均，`temp_raw` 与 `temp_filtered` 双上报，前端同图双曲线对比
- 合加速度 `sqrt(ax²+ay²+az²)`：>2.2g 或 <0.3g 判撞击（`alarm_type=4`）
- 倾角 `pitch=atan2(ax,√(ay²+az²))`、`roll=atan2(ay,√(ax²+az²))`，`tilt_angle=max(|pitch|,|roll|)`，连续 3 次（1.5s）越界才判倾倒（`alarm_type=3`）
- 状态机：`ARMED(0)` 布防 → `ALARM(1)` 报警（LED 500ms 闪 + 蜂鸣器 4kHz）→ `UNLOCKED(2)` NFC 口令 `UNLOCK:2026` 签收（短鸣两声 + LED 常亮），KEY0 长按 2s 或云端 `cmd_lock_state=0` 重新布防

## 验证状态

| 项 | 结果 |
|---|---|
| 固件算法 + SHA256/HMAC 主机自检（gcc 11.4.0） | `PASS=88 FAIL=0` |
| Python 与 C 数值一致 | `tools/algo_ref.py` 生成的用例与预期无差异 |
| 设备侧源码语法（厂商头文件 stub，`-Werror`） | 零错误零告警 |
| 后端接口 + WS | 全部实测通过（含 400 校验、控制回写日志） |
| 前端端到端（真实后端 simulator） | ego-browser 实测通过，`pageErrors=[]`，截图 `docs/screenshots/final_e2e_backend.png` |
| `hb build -f` 交叉编译 / 烧录 | 🟡 已在 WSL2 `/root/ohos/openharmony-v4.0-release` 完成真实整机链接（**758/758 步，0 错，0 未定义符号**），产出 `tools/toolchain/out/OHOS_Image.bin`（`438,608 B`，41.8% Flash）与 `OHOS_Image.hex`（`1,233,613 B`，gitignored；详见 [docs/TOOLCHAIN_SETUP.md](<E:\Aiproject\鸿蒙单片机\docs\TOOLCHAIN_SETUP.md>)），待 ST-LINK 烧录 |
| 真实阿里云 MQTT 上行 / AMQP 下行 | 🟡 `firmware/device_triples.h` 已生成（待设备联网激活 `coldchain01`）；AMQP 5671 已于 2026-12-28 在 `korea` Linux 实测通过（见 [server/README.md](<E:\Aiproject\鸿蒙单片机\server\README.md>)） |
| NFC 实物签收 | ⬜ 需手机 + 实物标签 |

验收逐条步骤见 [docs/ACCEPTANCE.md](<E:\Aiproject\鸿蒙单片机\docs\ACCEPTANCE.md>)。
