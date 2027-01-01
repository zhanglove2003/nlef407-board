# NLEF407 开发板工作区

板端自报 **OpenHarmony 3.2 Release / User 1.0.0.0**，不是工程目标 v4.0-release；运行快照也未见预期的 coldchain 任务。

## 目录地图

| 文件 | 用途 | 维护者写范围 |
|---|---|---|
| [协同约定](AGENTS.md)与本页 | 分工、入口、操作权限 | 汇总者 |
| [规格](specs/board-spec.md) · [冲突](specs/conflicts.md) | 查接口、引脚和未证实项 | 规格负责人，限 specs 文档 |
| [原始资料](specs/原始资料/) · [校验表](specs/原始资料/SHA256SUMS.txt) | 硬件参数、引脚表、原理图、教程的本地副本 | 资料管理员，不覆盖原件 |
| [现场记录](live/live-probe-2027-01-01.md) | 命令、任务表、启动过程及证据边界 | 现场记录者，按日期建档 |
| [串口原文](live/raw/) · [启动日志](live/raw/boot-log-20270101-175837.log) | 保留原始字节与主机时间 | 采集者，只增不改 |
| [工具说明](tools/README.md) · [探测脚本](tools/serial_probe.py) | 限定命令的只读查询 | 工具负责人，限 tools |

## 本次实测速览（2027-01-01）

- COM7，115200 8N1，CP210x 驱动特征，收到 `OHOS #`。
- 用户手动复位后，启动横幅显示 NLEF407、168 MHz；系统和应用服务初始化完成。
- 18 条 Shell 命令、10 个任务；`e`、`version` 不存在。固件身份基于运行特征，未经哈希鉴定。
- 内存池 1 MiB，空闲 935660 B；仅见回环接口，板端时间未校准，三个目录查询均失败。

## 复现方法

在本目录执行 `python -B tools/serial_probe.py --help` 仅显示帮助。确认本次收发授权和串口归属后，用 `python tools/serial_probe.py --port COM7` 监听 10 秒，无输出才发一次回车换行。白名单查询见[工具说明](tools/README.md)，不要将默认模式当成纯被动抓取。

## 下一步候选

1. 启动日志已补采。若需复核，先获授权并开启纯被动监听，再由用户按复位键。
2. 核实镜像来源；烧录项目固件必须另获用户批准。
3. `sys_led` 改变状态，`ping` 涉及联网，均须先问用户。

## 项目原文档

[硬件约束](../docs/HARDWARE_CONSTRAINTS.md) · [离线串口设计](../docs/OFFLINE_SERIAL_CONFIG_DESIGN.md) · [固件说明](../firmware/README.md) · [工作区文件索引](../工作区文件索引.md)

## 代码仓库

- 本地 Git 仓库已初始化（分支 `main`，首次提交 `bbaccca`）；GitHub 私有仓库：https://github.com/zhanglove2003/nlef407-board 。
- 远程推送待确认：`gh` 已登录、代理可用，但当前环境的 Git 凭据助手无法创建管道，尚未推送。
- 已排除入库：`资料/`、`tools/flash/`、`board-workspace/specs/原始资料/` 的 pdf/docx/xlsx、`firmware/device_triples.h`、`cloud/aliyun_env.json`、`server/venv/`、`tools/toolchain/` 下的本机工具链、`out/` 与 `build_output/`。
