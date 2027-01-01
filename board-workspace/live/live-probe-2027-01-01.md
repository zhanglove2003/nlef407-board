# 2027-01-01｜NLEF407 串口实测（北京时间）

**板端启动横幅报告 OpenHarmony 3.2 Release、User 1.0.0.0、168 MHz。** 工作区面向 v4.0-release，两者不能混用。

## 链路与证据

| 主机时间 | 原始日志 | 取证内容 |
|---|---|---|
| 17:51 | [枚举与唤醒](raw/serial-probe-20270101-175059.log) | COM7，115200 8N1，无流控，DTR/RTS=False。被动 10 秒 0 字节；发一次 `\r\n`，收 10 字节 `\r\n\rOHOS # ` |
| 17:52–17:53 | [命令与任务](raw/serial-probe-shell-20270101-175236.log) | 先收 1 秒，再逐条查询、各收 4 秒 |
| 17:54–17:55 | [系统信息](raw/serial-probe-sysinfo-20270101-175414.log) | 7 次查询，498 字节 |
| 17:58 | [启动日志](raw/boot-log-20270101-175837.log) | 用户手动复位，采集端纯被动 |

注册表 `\Device\Silabser0 → COM7` 符合 CP210x 驱动特征，与原理图 CP2102 一致。`Get-PnpDevice` 和 `Win32_SerialPort` 查询被拒（HRESULT `0x80041003`），未取得 USB VID/PID，不能据此确认桥片具体型号或板载 ST-LINK。

## 启动日志

17:58:38.757–17:58:56.750（+08:00），接收 36 块共 1544 字节，未发送、未重试。横幅原文节选：

```text
Welcome to use NLEF407 board!
Systerm version: OpenHarmony 3.2 Release
User    version: 1.0.0.0
Systerm Clock  : 168000000
```

`entering kernel init...` → hilog / hievent / HDF DeviceManagerStart → `mount` → SAMGR `Bootstrap core services(count:2)` → `Entering scheduler` → `OHOS #` → 两项核心服务初始化成功（0 ms、12 ms）→ `Initialized all system and application services!` → `Bootstrap dynamic registered services(count:0)`。

`[HDF:E/HDF_LOG_TAG]DeviceManagerStart in` 为 E 级日志，后续服务初始化成功，不能仅凭该行判故障。板端日志时间 `01-01 00:00:00.087–00:00:00.168`，RTC 未见校准，事件排序用主机时间。`mount` 字样不证明目录可访问。

## Shell 快照（用户复位前）

`help` 返回 18 条命令。以下是回显，不是可执行白名单。

```text
*******************shell commands:*************************

cat      cd       cp       date     free     help     ifconfig ls
memusage mkdir    ping     pwd      reboot   rm       rmdir    sys_led
task     touch
```

`task` 返回 10 个任务，原字段按列排版：

| TID | Priority | Status | StackSize | WaterLine | StackPoint | TopOfStack | EventMask | SemID | TaskEntry | name |
|---|---|---|---|---|---|---|---|---|---|---|
| 0 | 0 | Pend | 0x2000 | 0x164 | 0x6800b92c | 0x68009a90 | 0 | 0xffff | 0x801ddd5 | Swt_Task |
| 1 | 31 | Ready | 0x1000 | 0xe4 | 0x6800c9f4 | 0x6800bad8 | 0 | 0xffff | 0x801e459 | IdleCore000 |
| 2 | 3 | Running | 0x1000 | 0x3d8 | 0x68012dec | 0x68011f58 | 0x1 | 0xffff | 0x801a709 | ShellTaskEntry |
| 3 | 8 | Ready | 0x1000 | 0x1d4 | 0x68014de4 | 0x68013f88 | 0x1 | 0xffff | 0x80279e5 | ShellThread |
| 4 | 25 | Ready | 0x1000 | 0x15c | 0x680161ac | 0x68015308 | 0 | 0xffff | 0x80172c9 | TCP/IP |
| 5 | 9 | Pend | 0x800 | 0x5f4 | 0x68017634 | 0x68016ff0 | 0 | 0xffff | 0x80364d9 | Bootstrap |
| 6 | 10 | Pend | 0x1000 | 0x640 | 0x68018644 | 0x68017800 | 0 | 0xffff | 0x80364d9 | hiview |
| 7 | 10 | Ready | 0x400 | 0x11c | 0x68018b0c | 0x68018828 | 0 | 0xffff | 0x802bf91 | SysLedThread |
| 8 | 10 | Ready | 0x1000 | 0x194 | 0x68019b5c | 0x68018c68 | 0 | 0xffff | 0x802cff9 | TestThread |
| 9 | 10 | Pend | 0x1000 | 0x3f0 | 0x6801aaac | 0x68019c78 | 0x4 | 0xffff | 0x802c0a9 | Rs485Thread |

| 查询 | 原始结果或关键值 |
|---|---|
| `free` | total 1048576 / used 112916 / free 935660 B；系统内存池，不是片内 SRAM 容量 |
| `memusage` | `Mem WaterLine: 113880` |
| `ifconfig` | 仅 `lo`：127.0.0.1，掩码 255.0.0.0，网关 127.0.0.1，`Running Link UP` |
| `date` | `Thu Jan  1 00:16:05 1970`，即 1970-01-01 00:16:05 |
| `ls /`、`ls /system`、`ls /storage` | 均返回 `[ERR][ShellTaskEntry]No such directory`，不代表没有存储硬件 |
| `e`、`version` | `e:command not found`、`version:command not found` |

## 运行特征判断

板端呈现 OpenHarmony 轻量系统标准 Shell 特征，有 Bootstrap、hiview、SysLedThread、TestThread、Rs485Thread。没有 `e` 命令、coldchain 命名任务或启动标记，与[工作区注册并自动启动 coldchain 的设计](../../firmware/app_main.c)不符。判断当前运行的不是工作区预期的 coldchain 镜像；未读取 Flash 或比对镜像哈希，不能排除代码被编入但未启动。

前三次串口会话未捕获启动阶段；随后由用户手动复位补采。采集端未复位、烧录、联网或更改配置。
