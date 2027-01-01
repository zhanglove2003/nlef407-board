# OLED-01 · nlef407 的 SRAM 颜色观察程序

适用目标为新大陆 nlef407 / STM32F407ZGT6。只在 opi 完成交叉构建和离线开发自测。**实物颜色、ST-LINK 与 ROM 串口通路均为 UNTESTED**。这里的说明供后续获准现场操作时使用。本轮未接板、操作串口、烧录、复位或测试网络。

主交付为 [probe.bin](probe.bin)，配套 [ELF](probe.elf)、[Intel HEX](probe.hex)、[校验清单](SHA256SUMS)、[原始构建报告](report.txt) 和 [回传复建记录](roundtrip.txt)。无业务固件、操作系统、凭据、Flash 写入、串口或网络代码。程序会占用 SRAM，切换时钟和 GPIO，结束后停在等待循环，**不能无损返回被中断的业务程序**。

## 如何看屏

![从 opi 上的 GPIO 轨迹还原的七幅明暗图样](patterns.svg)

1. 在相同环境光下观察两轮。可在面板边放中性白卡，避免自动白平衡、过曝、反光或屏幕贴膜干扰判断。记录实物朝向。图片中的白块仅表示开位。
2. 四根竖条使用相同驱动参数，贯穿全部 64 行。比较每根竖条的上、中、下颜色。再看互补棋盘，检查色界是否固定在相同物理行。横条用于辨认位置，逻辑行范围依次为 4–11、28–35、52–59。屏幕安装方向可能与逻辑方向相反。
3. 每幅显示约 900 ms 后关屏约 1300 ms，第七幅为全零图样。两轮名义等待总计 30.8 秒，另有约 150 ms 起始等待和写屏开销。单像素最多亮 6 个窗口，名义占空比不超过 17.54%。对比度参数由原驱动的 0xCF 降至 0x48。最后清零、关闭电荷泵和显示，进入 WFI。亮屏期间不要打断点或暂停内核，CPU 被停住时软件无法保证关屏。
4. 现场分别记录上、中、下的观察颜色以及固定分界所在行。若不亮、偏移、信号不明或照片白平衡不可靠，保持未判定。观察只能描述本块屏在这套驱动下的发光表现。不能由一位图样推断控制器型号、排除其他模式或声称实现了 RGB。

## 产物与内存边界

| 项目 | 本次构建值 |
|---|---|
| BIN | 1440 字节，SHA-256 `50393d988776b6763ef661f7698cfb73574c2a0b7c89c7607bd7cf51b37db5e9` |
| 独占 SRAM1 窗口 | `[0x20010000, 0x20018000)`，32 KiB，避开低 64 KiB。只有前 1440 字节随文件装载 |
| 唯一 ELF LOAD 段 | VMA = LMA = `0x20010000`，最后一字节 `0x2001059F`，无 .data/.bss 搬运依赖 |
| VTOR / 初始 MSP | `0x20010000` / `0x20018000`。下降栈 `[0x20017800, 0x20018000)`，8 字节对齐 |
| 复位向量 / 首条指令 | 第 2 字 `0x20010201` 含 Thumb 位，指令地址 `0x20010200`。默认异常向量 `0x2001022F` |
| 状态字 | `0x20017000`。启动 0x0100，显示 0x03rk，间隔 0x02rk，r 为轮次 0/1，k 为图样 0–6。正常结束 0x600D，时钟异常 0xE001，计时超时 0xE002，异常码为 `0xDEAD0000 | IPSR`（按位或）。完成标志仅说明程序走完，不代表面板收到数据 |

## ST-LINK / SWD 主路径

仅供获授权的现场人员。先核对目标芯片、SWD 接线、供电与共地、调试访问、独占状态及停止业务的许可。以已配置且目标已安全暂停的 OpenOCD 会话为起点。要求特权 Thread 模式、无活动异常、无遗留 DMA、看门狗或其它对 GPIO、时钟和 SRAM 的占用，未受 MPU 执行限制，已确认调试工具的 RAM 工作区不覆盖本窗口。若现场另获复位许可，按现场授权先建立安全暂停状态。连接不确定、寄存器不符或需要改变保护时停止，不在现有业务运行中直接覆盖 RAM。

下列命令按 [OpenOCD 通用命令手册](https://openocd.org/doc/html/General-Commands.html) 编写，未在现场执行。逐步输入，禁止整段无人值守执行。先确认现场文件长度和 SHA-256 与清单相符。仅使用 BIN 的明确 SRAM 地址，不调用下载到 Flash 的命令、擦除、自动复位或一键烧录。

```tcl
reg xpsr
reg control
load_image E:/Aiproject/鸿蒙单片机/tools/oled-probe/probe.bin 0x20010000 bin
verify_image E:/Aiproject/鸿蒙单片机/tools/oled-probe/probe.bin 0x20010000 bin
mdw 0x20010000 4
```

读寄存器时先确认 IPSR 为 0 且 CONTROL.nPRIV 为 0，再执行装载。必须核实 1440 字节全部一致，首四字依次为 `20018000 20010201 2001022f 2001022f`。任何错误即停止。符合条件后清除旧诊断标志，屏蔽普通中断，设置 MSP 和 Thumb 状态，从首条指令恢复执行。启动代码再次装入 MSP、关闭继承的 SysTick、设置 VTOR，使用内部 HSI 16 MHz。

```tcl
mww 0x20017000 0
reg primask 1
reg control 0
reg msp 0x20018000
reg xpsr 0x01000000
resume 0x20010200
```

观察至两轮结束。现场允许且支持运行中读 SRAM 时，可用 `mdw 0x20017000 1` 查看状态，切勿在亮屏阶段暂停。无显示时若无完成状态，应保留原始证据并停止，不盲发其它指令。终点为 `0x20010228` 附近的 WFI 循环。恢复原业务另行授权。

## 系统串口引导备选

[ST AN3155 §3.5–3.6](https://www.st.com/resource/en/application_note/an3155-how-to-use-the-usart-protocol-in-the-bootloader-on-stm32-mcus-stmicroelectronics.pdf) 描述向量表、Go 和 Write Memory。要先按 [ST AN2606 对应 STM32F40xxx/41xxx 章节](https://www.st.com/resource/en/application_note/an2606-introduction-to-system-memory-boot-mode-on-stm32-mcus-stmicroelectronics.pdf) 核实目标批次、ROM 版本、可用 SRAM 区间、保留空间、BOOT 条件及可用 USART。这里未核实具体 ROM、引导脚、桥接器、串口线序、电平或端口，不能把普通应用串口视作已进入 ROM 引导。若条件不明或需额外复位、改保护则停止。

若现场另获授权、ROM 已就绪且确认支持 RAM 读写和 Go，用同一 BIN，按下表顺序写入 SRAM 并完整回读比对。全部相同后 Go 参数为向量表基址 **0x20010000**。ROM 从基址装入 MSP 并取基址 + 4 处保存的入口值。不能将 SWD 的指令地址当 Go 参数。此方案不需要 Flash 操作，不附带任何自动操作串口的脚本。

| 写入起点 | 长度 |
|---|---|
| 0x20010000、0x20010100、0x20010200、0x20010300、0x20010400 | 每块 256 B |
| 0x20010500 | 160 B，结束于 0x2001059F |

## 源码依据与复现

- 本地资料包 `资料/3. 系统源码/openharmony-v4.0-release.tar.gz` 内的 `device/board/newland/nlef407/liteos_m/drivers/oled/`。源文件 `include/oled.h` 第 11、23–34 行及 `src/oled.c` 第 46–75、101–113、221–232、390–432 行确定 PB0 时钟、PF11 数据、PB2 命令/数据、PC13 低有效片选，MSB 先发，SCLK 上升沿，PB1 复位未使用。启动时预置输出电平，只设置这四个管脚。没有物理复位脉冲，要求屏已正常上电。
- 每页 128 字节，按 `page=y/8`、`bit=y%8` 排列。逐页发送 `B0+page, 02, 10`，沿用厂商 OledClear 的整页起点。原厂 OledSetPos(0,y) 低列为 01，与整页清屏不同。实物若有列偏移需记录，不能据此判断颜色。原厂控制器注释互相冲突，未假定具体型号。管脚以原厂定义为依据，本轮未现场测线。
- 同一资料包的 `main_entry/STM32F407ZGTx_FLASH.ld` 第 55–66 行给出主 SRAM 范围，SoC SDK 的 `stm32f407xx.h` 第 174、925–926、998–1008 行给出中断号、SRAM 分区和 GPIO/RCC 基址。本程序只使用 [sram.ld](sram.ld)，不链接原厂 Flash 脚本。
- 仅用 SSH 连接池把 [start.S](start.S)、[sram.ld](sram.ld)、[probe.c](probe.c)、[build.sh](build.sh)、[verify.py](verify.py) 放到 opi 新隔离目录。进入该目录执行 `sh build.sh`。按[工具链入口](../../docs/TOOLCHAIN_SETUP.md)使用 Arm GNU 14.2.Rel1。构建脚本还会生成反汇编、符号表、链接图、栈开销、明暗图样和校验清单。
- opi 原目录 `/tmp/oled01-dev.sunBxdac`，复建目录为其下 `roundtrip/reproduce`，临时目录可能清理。开发自测检查 ELF、BIN、HEX、向量、静态栈预算及同一 C 发送函数的引脚轨迹，模拟正常流程、时钟失败和计时器失败。主机版用替身记录引脚和时间请求，未执行 ARM 机器码或实测电气时序。
