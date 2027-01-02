# 智能冷链 / 精密物品运输监测仪（OpenHarmony + 阿里云 IoT + Web 上位机）

NOH-MI（STM32F407ZGT6 / OpenHarmony LiteOS-M）设备、阿里云 IoT、FastAPI 服务和浏览器控制台的实验项目。PR #5 已并入 `main`；2027-01-02 的显示精简与 I2C 总线恢复在后续修正 PR 中。Issue #1–#4 保持 open。

> **音频与控制台仅限隔离实验环境原型，不得接入公网或真实业务网络。**
> 板端 `stream_client` 取流仅支持 `http://` + 数值 IPv4，不解析域名、不支持 TLS/HTTPS。服务端 TLS 反代不能让板端支持 HTTPS；`X-Console-Token` 仍通过明文 HTTP 请求头发送。
> 公网部署前须补齐域名解析、安全传输（TLS 或等效保护）、端到端验证，并分离控制台凭证与设备凭证。BSP 厂商驱动明文日志、缺少生产登录/鉴权及逐设备授权均阻断生产部署；解决前不得使用真实凭据。

证据见[验证状态矩阵](board-workspace/verification-status.md)；[Issue 正文草稿](board-workspace/issue-updates.md)仅供授权后同步。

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

## 联调条件（尚未放行）

- 演示优先使用上面的离线模式。板端联调需另获授权，仅用隔离实验网络、虚构数据和一次性实验令牌；不得将演示服务直接暴露到公网。
- 先修复并复验配网任务退出和命令拒收，再按[验收清单](docs/ACCEPTANCE.md)安排获授权的 ST-LINK 烧录、实板与端到端联调。上面的安全阻断项未解除前，不进行真实业务接入。

## 接口摘要（详细见 docs/API_CONTRACT.md）

- `GET /api/health`、`GET /api/history?limit=50`（升序）、`GET /api/alarms?limit=100`（倒序）
- `POST /api/control`：灯、风扇、蜂鸣器、锁定、阈值和音乐控制；`GET /api/commands`、`GET /api/commands/{cmd_id}` 查询命令。HTTP 可省略 ID 由服务端补齐；直发 Alink 动作必须带 `cmd_id`，缺少时执行前拒收，可关联时回 400。
- `GET /api/music/tracks` 与 `GET /api/music/stream/{track_id}`：曲目目录和 HTTP 块流。标称 256 样本：负载 128 B，含 16 B 块头共 144 B/32 ms；纯负载 4000 B/s，含头 **4500 B/s（36 kbit/s）**。未含 HTTP/TCP/串口/Wi-Fi 开销，两者都不是已验证的稳定安全线。
- `WS /ws/realtime`：`snapshot`、`telemetry`、`alarm`、`command`、`music`。Alink 下行 `thing/service/property/set`，上行 `thing/event/property/post`；平台受理不等于设备执行或物理反馈。

## 算法要点

- 温度 N=5 滑动平均，`temp_raw` 与 `temp_filtered` 双上报，前端同图双曲线对比
- 合加速度 `sqrt(ax²+ay²+az²)`：>2.2g 或 <0.3g 判撞击（`alarm_type=4`）
- 倾角 `pitch=atan2(ax,√(ay²+az²))`、`roll=atan2(ay,√(ax²+az²))`，`tilt_angle=max(|pitch|,|roll|)`，连续 3 次（1.5s）越界才判倾倒（`alarm_type=3`）
- 状态机：`ARMED(0)` 布防 → `ALARM(1)` 报警（LED 500ms 闪 + 蜂鸣器 4kHz）→ `UNLOCKED(2)` NFC 口令 `UNLOCK:2026` 签收（短鸣两声 + LED 常亮），KEY0 长按 2s 或云端 `cmd_lock_state=0` 重新布防

## 验证状态

本次返工固件主机/桩七组共 **1271/1271**：algo 88/88、display 132/132、audio 58/58、provision 78/78、console 246/246、provision_service 87/87、mqtt_reject 582/582。服务端 39/39、Web 689 断言为既有记录，不计入固件合计。详见[验证状态矩阵](board-workspace/verification-status.md)。

PR #5 实板烧录启动、实际显示与音频、按键、配网和云端闭环均为 **UNTESTED**；既往基线板测不外推到此分支。
