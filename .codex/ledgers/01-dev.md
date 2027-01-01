# 一号秘书 · 研发交付台账

2026-12-29 北京时间 · 鸿蒙单片机 `13f6694b-4fdf-4d59-8a3a-aedcd7209108` · `E:/Aiproject/鸿蒙单片机`  
[总账](../../TASK_LEDGER.md) · [章程](../../AGENTS.md) · [到期清单](../../DUE_CHECKS.md)

## 在任与工作边界

- 本岗 `01a2c117-45ae-7d73-aebc-5421738e85c6` 原对话转岗，唯一直属上级为执行总裁 `01a2c180-de40-76b2-9f34-bdcd901210cf`。承接原二号的 CC1 研发证据。负责固件、协议、配置工具、模拟设备、代码及获准的远端构建与自测。独立复审由执行总裁协调三号，本岗不自行验收、不合并 PR。
- 换岗计数延续。实质输入 3 次（领岗、CC1、OLED-01），上轮结束 16 次，至本次台账写入累计工具 48/70 次，60 次停新。直属打工人及在途均为 0。核对时同项目桌面可见 4/16 席，均为管理置顶。到期清单无登记事项。

## OLED-01 · SRAM 屏幕颜色诊断

**研发状态**　程序、可装载镜像和 opi 离线开发自测证据已交付，待独立复审和现场观察。仅新增 `tools/oled-probe/` 并更新本台账，未改业务源码、总账或其它岗位记录，无 Git 提交。未接板、复位、操作串口、烧录或测试网络。总账显示现场授权由二号执行。

- [精确加载说明](../../tools/oled-probe/README.md) · [BIN](../../tools/oled-probe/probe.bin) · [ELF](../../tools/oled-probe/probe.elf) · [HEX](../../tools/oled-probe/probe.hex) · [SHA-256](../../tools/oled-probe/SHA256SUMS) · [离线图样](../../tools/oled-probe/patterns.svg)。
- `probe.bin` 为 1440 B，SHA-256 为 `50393d988776b6763ef661f7698cfb73574c2a0b7c89c7607bd7cf51b37db5e9`。仅一个 SRAM LOAD 段，0x20010000–0x2001059F。VTOR 0x20010000，MSP 0x20018000，Thumb 向量 0x20010201，SWD 首条指令 0x20010200。状态字 0x20017000，完成 0x600D。保留整个 32 KiB 窗口。串口引导仅为备选，Go 参数为基址，未确认具体 ROM 及线路。
- 按原厂 oled.h 和 oled.c 采用 PB0 时钟、PF11 数据、PB2 命令/数据、PC13 片选，PB1 不动。按 OledClear 的 02/10 列起点逐页送出 8 × 128 字节。上中下横条、四条全高同驱动竖条、互补棋盘及全零暗场各两轮，约 900 ms 显示加 1300 ms 关屏。结束清零并关闭显示。不得在亮屏期间暂停内核。
- [构建报告](../../tools/oled-probe/report.txt) · [回传复建](../../tools/oled-probe/roundtrip.txt)。opi（本次连接池经 opi-korea 到 MyOpi，aarch64）隔离目录 `/tmp/oled01-dev.sunBxdac`，只同步独立无凭据文件。Arm GNU 14.2.Rel1 下 `sh build.sh` 首次与全新目录复建均退出 0。128 个向量表字、栈区 2048 B、静态预算 416 B、未定义符号 0、HEX 回转与地址核对均符合构建检查。主机替身还原 14 个阶段，正常及两项故障注入 3/3，失败 0。回传后 `sha256sum -c` 核对 8/8，重建镜像及报告逐字节一致，退出 0。连接池同步使用绝对路径，单传相对路径曾报找不到 start.S。
- **UNTESTED**　ARM 实机执行、实际电气时序、物理面板颜色、分区边界及串口引导可用性。主机替身只核对程序发出的逻辑序列。请执行总裁回收，现场记录应区分观察结果与控制器能力，不能据一位驱动判定面板缺少其它模式。

## CC1 sim-v1 · 离线串口配置

**交付状态**　协议和同进程模拟原型已有本地文件，按最新总账，CC1-R1 静态复审 FAIL，F1–F6 尚未派修。本轮未处理 CC1。总账未见已核实的提交，远端仅有隔离自测记录，无部署或烧录证据。

| 范围 | 本地证据与静态核对结果 |
|---|---|
| 模拟协议 | [协议](../../protocol/serial-config/README.md)第 3–9、77–119 行与 [注册表](../../protocol/serial-config/registry.json)对应版本 1、schema 1、27 字段，口令仅布尔状态。[向量](../../protocol/serial-config/vectors.json)含 HELLO、PING 各一对请求与 ACK，另有 COMMIT NACK，共 5 帧。 |
| 编解码与模拟事务 | [wire.py](../../tools/serial-config/wire.py)第 10–16、110–155 行读取注册表，处理 CC1 帧、CBOR 与 CRC32C。单帧载荷 192 B，分片 128 B，总上限 2048 B。[simulator.py](../../tools/serial-config/simulator.py)第 152–263、275–385 行含能力核对、暂存、校验、预览、提交、回读、回滚、恢复出厂与故障注入。快照只在进程内保留，掉电为提交标记前后的模拟中断。 |
| Windows 原型 | [说明](../../tools/serial-config/README.md)第 3–24 行、[gui.py](../../tools/serial-config/gui.py)第 11–44、217–236、303–339 行。Python/Tkinter 四组配置页及白名单模板，未交付草案中的 WPF 或 EXE。只枚举 COM 名，非 SIM 连接直接返回。保存与模拟联网分开，后者只返回 `SIMULATED_ONLY` 并递增模拟计数。 |

### 开发自测与复现入口

- [历史报告](../../tools/serial-config/TEST_REPORT.md)第 3–12、14–70 行记录 opi（连接池当时解析至 opi-cf），Linux aarch64、Python 3.10.12，隔离目录 `/tmp/ccsim.aMXKYSyT`。早期缺少 wire.py 退出 1，补齐后最终合并命令退出 0，15 项通过、0 失败。与 [test_serial.py](../../tools/serial-config/test_serial.py)第 10–195 行的 5 项 WireTests、10 项 Simulation 逐名一致。总账记录接任时 9 份文件的 SHA-256 与报告相符，本轮未重算，报告本身不在清单内。
- 示例将上报周期从 2 改为 5，丢 ACK 后重试 1 次，版本 1，状态 COMMITTED，模拟联网调用 0 次。该数字仅指示例。[独立动作自测](../../tools/serial-config/test_serial.py#L89)另行断言提交后为 0、显式模拟联网后为 1。无真实网络验证。
- 获准复现时仅将上述两个目录中的模拟代码、协议和说明按原相对路径置于 opi 新隔离目录，按[运行说明](../../tools/serial-config/README.md#L26)进入 `tools/serial-config`，依次使用 `python3 -B -m unittest -v test_serial` 和 `python3 -B simulator.py`。AST 与哈希复核命令见报告第 21–22 行。旧临时目录存续未核实。
- Windows 入口为 [start.cmd](../../tools/serial-config/start.cmd) 或项目根目录下 `py -3 -B tools/serial-config/gui.py`，依赖 Python 3.10+ 和 Tcl/Tk。仅记录入口，需另获准实跑，只选 SIM 并使用虚构数据。

### 未交付、未验证与阻塞

- Windows GUI 为 **UNTESTED**。已有证据仅覆盖静态结构和无 Tk 的字段转换。窗口启动、中文与 DPI、COM 枚举与禁用提示、按钮及文件对话框均待获准单列实测。
- 板端配置服务尚未交付。[设计草案](../../docs/OFFLINE_SERIAL_CONFIG_DESIGN.md)第 3、6–9 节和[固件清单](../../tools/serial-config/README.md#L58)列出 UART1 独占与日志隔离、KEY2 维护入口及 READY、PAIR/CONFIRM 与加密防重放、LittleFS 双槽持久化、旧 KV 清退、断电恢复、STA 门控与射频静默。真串口握手、固件构建、烧录、实板读写和真实联网均无本阶段实测依据，保持 **UNTESTED**。禁止将模拟档用于实板。
- 本次静态交接无阻塞。后续修复和复审由执行总裁安排。Windows 实跑、固件集成、实板及联网需相应授权，鸿蒙编译仅限远端香橙派 opi。
