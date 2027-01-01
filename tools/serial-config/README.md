# 冷链监测仪 · 离线配置工作台

**第一阶段 / sim-v1**　只使用虚构配置。程序不打开物理串口、不读板端数据、不发送 Wi-Fi 凭据、不访问网络。所有模拟状态在同一进程内保存，退出即重置。

## Windows 启动

将本目录与 [protocol/serial-config](../../protocol/serial-config/README.md) 保持原相对路径。需带 Tcl/Tk 的 Python 3.10 或更高版本，使用标准库，不依赖 pip、云账号、浏览器或串口驱动库。原设计采用 WPF，本阶段为了复用同一套协议和模拟实现改用 Tkinter，未打包 EXE。

在允许运行 Windows GUI 的环境中双击 [start.cmd](start.cmd)，或从项目根目录运行以下命令。本轮没有在本机执行。

```powershell
py -3 -B tools/serial-config/gui.py
```

启动失败若提示 tkinter 缺失，使用带 Tcl/Tk 的 Python 安装环境。实际 COM 名来自只读注册表。选择 COM 后点连接会提示已禁用，GUI 不会向设备发探测帧。

## 三分钟走通模拟流程

1. 选择 SIM / nlef407，点“连接”。设备能力页核对 sim-v1 与 27 个字段。读取配置可放弃当前暂存。
2. 用虚构名称编辑无线网络，勾选固定圆点遮罩模拟口令状态。没有口令输入框。选择 Static 后编辑地址、前缀、网关和 DNS。其他页可修改 MQTT、设备别名、时间、日志、阈值与校准。设备不执行这些设置的实际外设动作。
3. 将上报周期从 2 改成 5，点“校验并暂存”。在右侧预览差异，双击查看完整值。继续编辑会使候选失效。点“只保存配置”并确认，回读版本 1。保存不触发联网。
4. “联网测试 · 模拟”单独返回 SIMULATED_ONLY。它既不提交草案，也不验证网络。回滚和恢复出厂都先预览，再点“只保存配置”。恢复出厂清除回滚历史。
5. 导出仅包含允许字段的 32 KiB 以内 JSON 模板，省略 SSID、口令状态、服务地址、设备别名、网络地址等。导入会校验板型、schema、白名单、重复键和字段类型。导入后仍需手工暂存与提交。
6. 断开再连接可读同进程快照，关闭窗口后快照销毁。界面只展示状态和错误码，不记录原始帧。请勿把真实秘密填入任何普通字段。

## 在远端验证

通过 ssh-pool 将两个目录同步到 opi 的隔离目录，保持相对路径。从对应目录执行下列命令。

```sh
cd tools/serial-config
python3 -B simulator.py
python3 -B -m unittest -v test_serial
```

[测试报告](TEST_REPORT.md)区分实跑数据和待验证项。[协议说明和向量](../../protocol/serial-config/README.md)描述帧与事务。GUI 使用 [gui.py](gui.py)，应用层由 [simulator.py](simulator.py) 提供，帧和 CBOR 见 [wire.py](wire.py)。

### 故障注入

```python
from simulator import Client, Device
device = Device()
client = Client(device)
client.connect()
client.read()
client.stage({"period": 5})
tx = client.tx
device.fault = "after_marker"
try:
    client.commit()
except ConnectionError:
    client.connect()
    print(client.status(tx)["state"])
```

设备故障可选 before_marker、after_marker。单次链路故障可用 client.fault 设置 drop、crc、lose_ack、timeout。版本不兼容可用 Device(version=2) 或 Device(schema=2)。测试仅在虚构数据内进行。

## 后续固件接入清单

- 依照[设计草案](../../docs/OFFLINE_SERIAL_CONFIG_DESIGN.md)实现单一 UART1 读写者、KEY2 维护窗口、READY 和 Shell 日志隔离。保留 KEY0 原功能。
- 实板档必须实现密钥保护、配对与加密、反重放、物理确认、STA 启动门控和独立联网授权。当前模拟档不得用于明文实板接入。
- 将 Device 的 validate、stage、commit、status 与 power_cycle 语义映射到板端配置服务。逐项验证 LittleFS、双槽提交标记、掉电恢复、旧 KV 清退和日志脱敏。模拟器只验证状态边界。
- 实板代码与脚本尚未改动。所有鸿蒙构建和编译型验证仅在远程香橙派 opi 上按[工具链说明](../../docs/TOOLCHAIN_SETUP.md)执行，禁止本机 WSL。上传时排除真实设备头。烧录、实板收发及实际联网另行批准。
