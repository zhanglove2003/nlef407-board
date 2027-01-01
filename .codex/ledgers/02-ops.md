# 二号秘书 · 运维与现场

## OLED-01 · 第二窗口最终回执 · 2026-12-29 19:56:09–19:56:45 北京时间

**同版 1440 B 已回读匹配并从 SRAM 运行一次。第二轮第七幅黑场阶段读到 0x0316。运行约 34.047 秒时一次采样读失败，当即停止并复位恢复。已核实内核运行、捕获清零和调试器退出。未取得 0x600D，未验证程序正常收尾。现场颜色和本次原界面恢复待上级回收目视证据。无需按键，不再重试。**

- 本岗 `01a2c196-5524-7db3-8696-feb20aaa6a62`。执行总裁 `01a2c198-fb0f-7ee0-a9d4-228ec23c7291` 转达总裁确认上一窗口始终可见蓝色 OpenHarmony，明确同意再试一次，已提前通知看屏。上一窗口反馈不能代替本窗口观察。到期表无登记，直属工人及在途 0。实质输入 5，含写入回读保守计 49/70，60 停新。只更新本台账，无提交、无远端操作。后续由执行总裁或其接班人收证交三号复审，严禁因换班重做。
- Windows 19:55:33 唯一 ST-LINK 状态 OK，已知调试客户端 0。Jim 无 binary 命令，离线改以 rb 读取、stdout 传回并按 Windows 换行处理逐字节核对。19:56:02.304 noinit 预核相对路径通过，.498 外部超时按期触发，NO_TARGET_ACTION、退出 0。硬件调用前本对话已预告。Windows 外层单调时钟和独立计时线程接管前启用，准备上限 22 秒，计划观察 35–36 秒，外层运行上限 38 秒，读错提前触发恢复，无等待回信。
- 19:56:09.667 起，同一 OpenOCD 进程 PID 29224、同一工作目录及 stdin 通路，初始化前用 `tools/oled-probe/probe.bin` 作全 1440 B 比对，HOST_RELATIVE_MATCH_1440。在装载前复验已审 SHA-256 `50393d988776b6763ef661f7698cfb73574c2a0b7c89c7607bd7cf51b37db5e9` 和前四字。唯一一次 100 kHz 复位下连接，双读保持、释放后稳定停核、身份及撤销临时复位捕获，特权 Thread、无活动异常、MPU、DMA/看门狗及工作区检查通过。无 Flash bank，监听禁用。
- 19:56:10.931 从 `0x20010000–0x2001059F` 读回 360 个 32 位字，按小端打包与 BIN 全量相同。19:56:10.940 发起运行，未暂停亮屏。七次状态依次为 `0300 0302 0304 0206 0211 0213 0316`，按 [probe.c 第 4–6、152–170 行](../../tools/oled-probe/probe.c#L152)，最后样本对应第二轮索引 6 的 BLACK 显示阶段，不能据此认定关屏成功、颜色或控制器响应。
- 19:56:44.987 第八次采样读失败，无法由日志区分 DHCSR、VTOR 或状态字中哪项读取失败，未再采样。**该次流程外层退出 1**。同毫秒进入恢复，.994 清除捕获，复位保持两次 DHCSR=0x02010001，19:56:45.004 复位中撤销停核，.156 释放。末两次 DHCSR=0x01010000，S_RETIRE_ST=1，S_RESET_ST/S_HALT/S_LOCKUP/C_DEBUGEN=0，VC_CORERESET=0，.892 CORE_RUNNING。OpenOCD 退出 0，19:56:56 Get-Process 查该 PID 和全部 OpenOCD 进程数均为 0。未证明所有业务功能。未读取原固件或业务数据，未擦写 Flash、动 BOOT/保护/驱动、开串口/摄像、主动联网、断电、复连或重试。

<details><summary>第二窗口原始输出摘录 · 北京时间</summary>

```text
19:56:09.667 WINDOW IMAGE_OK BEGIN 29224
19:56:09.686 xPack Open On-Chip Debugger 0.12.0+dev-02228-ge5888bda3-dirty (2025-10-04-22:44)
19:56:09.688 READY_HOST
19:56:09.688 STEP echo
19:56:09.688 srst_only separate srst_nogate srst_open_drain connect_assert_srst
19:56:09.688 0
19:56:09.688 0x00000000
19:56:09.688 0x00000000
19:56:09.688 oled.cpu
19:56:09.688 STEP prefile
19:56:09.688 HOST_RELATIVE_MATCH_1440
19:56:09.688 BINDATA_END
19:56:09.688 STEP enter
19:56:09.711 Info : STLINK V2J29S7 (API v2) VID:PID 0483:3748
19:56:09.711 Info : Target voltage: 3.242020
19:56:09.731 Info : clock speed 100 kHz
19:56:09.739 Info : SWD DPIDR 0x2ba01477
19:56:09.742 Info : [oled.bus] Examination succeed
19:56:09.742 Info : [oled.bus] gdb port disabled
19:56:09.742 Info : [oled.cpu] gdb port disabled
19:56:09.742 INIT_OK
19:56:09.742 STEP identify
19:56:09.747 HELD1 DHCSR=02010000
19:56:09.750 HELD2 DHCSR=02010000
19:56:09.752 DBGMCU=101f6413
19:56:09.755 VC_CORERESET=0
19:56:09.755 STEP resetstop
19:56:10.028 RELEASE DHCSR=02030003
19:56:10.037 HALT DHCSR=00030003
19:56:10.075 HALT DHCSR=00030003
19:56:10.081 CPUID=410fc241
19:56:10.083 STEP guard
19:56:10.086 HALT DHCSR=00030003
19:56:10.115 Info : [oled.cpu] Cortex-M4 r0p1 processor detected
19:56:10.196 Info : [oled.cpu] target has 6 breakpoints, 4 watchpoints
19:56:10.211 HALT DHCSR=00030003
19:56:10.214 GUARD_OK
19:56:10.214 STEP place
19:56:10.217 HALT DHCSR=00030003
19:56:10.931 SRAM_MATCH_1440
19:56:10.931 STEP launch
19:56:10.934 HALT DHCSR=00030003
19:56:10.940 RESUME_NOW
19:56:11.342 STEP statusword
19:56:11.351 STATUS=00000300
19:56:15.931 STEP statusword
19:56:15.942 STATUS=00000302
19:56:20.942 STEP statusword
19:56:20.952 STATUS=00000304
19:56:25.938 STEP statusword
19:56:25.947 STATUS=00000206
19:56:30.932 STEP statusword
19:56:30.941 STATUS=00000211
19:56:35.942 STEP statusword
19:56:35.950 STATUS=00000213
19:56:40.936 STEP statusword
19:56:40.947 STATUS=00000316
19:56:44.932 STEP statusword
19:56:44.987 Error: Failed to read memory and, additionally, failed to find out where
19:56:44.987 STOP statusword RuntimeError OPENOCD
19:56:44.987 STEP_FAIL failed to read memory
19:56:44.987 RECOVERY_BEGIN
19:56:44.994 CAPTURE_CLEARED
19:56:44.997 REC_ASSERT1 DHCSR=02010001
19:56:45.000 REC_ASSERT2 DHCSR=02010001
19:56:45.004 HALT_CLEARED_IN_RESET
19:56:45.156 DEASSERT_SENT
19:56:45.624 FINAL1 DHCSR=03010000
19:56:45.628 FINAL2 DHCSR=01010000
19:56:45.889 FINAL3 DHCSR=01010000
19:56:45.892 FINAL_VC_CORERESET=0
19:56:45.892 CORE_RUNNING
19:56:45.892 RECOVERY_END
19:56:45.892 shutdown command invoked
19:56:45.895 EOF
19:56:45.896 OPENOCD_EXIT 0 elapsed 36.23
[36381ms · external · exit 1]
Window2_PID_present=0
OpenOCD_processes=0
2026-12-29 19:56:56 +08:00
```

</details>

---

## OLED-01 · 单次窗口回执 · 2026-12-29 19:53:16–19:53:18 北京时间

**已复位接管，打开主机文件失败，未装载、未运行屏测。已在同一会话恢复并核实内核运行，待现场确认蓝色 OpenHarmony 画面。无需按键。** 此时窗已用完，不重试。颜色、诊断完成字、诊断运行后恢复均 UNTESTED。本次接管中止后的恢复有独立记录，不能推断全部业务正常。

- 本岗 `01a2c196-5524-7db3-8696-feb20aaa6a62`，上级 `01a2c198-fb0f-7ee0-a9d4-228ec23c7291` 已开窗并提前通知观察，现场基线为蓝色 OpenHarmony。到期表空。实质输入 4，含写入回读保守计 42/70，60 停新，未增员。仅改本台账，无提交、无远端操作。
- Windows 19:50:21 核唯一 ST-LINK、已知调试客户端 0。Python 外层单调时钟和独立计时线程经 stdin 控制单个 OpenOCD，接管前启动 22 秒上限，运行分支预设约 35–36 秒观察、38 秒超时，本次未到运行分支。19:52:37.351 用 noinit 核对 EXTERNAL_DEADLINE、NO_TARGET_ACTION、退出 0。已在本对话发硬件调用预告。实测按原审 SHA-256 复核 1440 B、向量与 OpenOCD，禁用监听，未设置 Flash bank，两工作区均为 0。原始硬件回显如下。
- 唯一一次连接为 USB ST-LINK、100 kHz、硬件复位下 SWD，先 MEM-AP 检查再处理延迟检查的 Cortex-M4。双读复位保持、ID、临时复位捕获设置和解除、释放及稳定停核通过。GUARD_OK 覆盖 IPSR、CONTROL、MPU、DMA 与 WWDG 时钟、IWDG 软件模式位、调试冻结及复位 VTOR。加载命令打开文件即失败，未到 SRAM 回读、状态字或启动。外层退出 1，OpenOCD 经清理退出 0。
- 报错当毫秒开始恢复，清除捕获，复位保持下撤销停机，再释放复位。末两次 DHCSR=0x01010000，S_RETIRE_ST=1、S_RESET_ST/S_HALT/S_LOCKUP/C_DEBUGEN=0，VC_CORERESET=0。19:53:48 核硬件会话 PID 29608 已退出。没有复连、额外测试、Flash 擦写、读取原固件或业务、串口、联网、摄像、断电或变更驱动/保护/BOOT。
- **离线定位**　Python 能读取原 BIN。随后只用 noinit，未配置探针。相同 stdin 传入解析后的绝对路径（进程所见为非 ASCII，45 字符），Jim open rb 重现 Unknown error、0 字节。两种 ASCII 相对路径 `tools/oled-probe/probe.bin` 与镜像目录下 `probe.bin` 均返回 1440 字节，Windows 标准输出还原 CRLF 后分别与原 BIN 全量相同。仅证明文件通路差异，尚未验证装载。禁止照搬原绝对路径或在本窗口重试。如执行总裁另开时窗，应固定工作目录并在同一进程初始化前按相同输入通道核对相对路径的全部字节。

<details><summary>Windows 单次接管与恢复原始摘录</summary>

```text
19:53:16.602 WINDOW IMAGE_OK BEGIN 29608
19:53:16.622 xPack Open On-Chip Debugger 0.12.0+dev-02228-ge5888bda3-dirty (2025-10-04-22:44)
19:53:16.623 READY_HOST
19:53:16.623 STEP echo
19:53:16.623 srst_only separate srst_nogate srst_open_drain connect_assert_srst
19:53:16.623 0
19:53:16.623 0x00000000
19:53:16.623 0x00000000
19:53:16.623 oled.cpu
19:53:16.623 STEP enter
19:53:16.657 Info : STLINK V2J29S7 (API v2) VID:PID 0483:3748
19:53:16.711 Info : Target voltage: 3.243636
19:53:16.730 Info : clock speed 100 kHz
19:53:16.738 Info : SWD DPIDR 0x2ba01477
19:53:16.740 Info : [oled.bus] Examination succeed
19:53:16.740 Info : [oled.bus] gdb port disabled
19:53:16.740 Info : [oled.cpu] gdb port disabled
19:53:16.740 INIT_OK
19:53:16.740 STEP identify
19:53:16.745 HELD1 DHCSR=02010000
19:53:16.747 HELD2 DHCSR=02010000
19:53:16.750 DBGMCU=101f6413
19:53:16.753 VC_CORERESET=0
19:53:16.753 STEP resetstop
19:53:17.039 RELEASE DHCSR=02030003
19:53:17.048 HALT DHCSR=00030003
19:53:17.086 HALT DHCSR=00030003
19:53:17.091 CPUID=410fc241
19:53:17.094 STEP guard
19:53:17.097 HALT DHCSR=00030003
19:53:17.128 Info : [oled.cpu] Cortex-M4 r0p1 processor detected
19:53:17.212 Info : [oled.cpu] target has 6 breakpoints, 4 watchpoints
19:53:17.227 HALT DHCSR=00030003
19:53:17.229 GUARD_OK
19:53:17.230 STEP place
19:53:17.233 HALT DHCSR=00030003
19:53:17.236 Error: couldn't open E:/Aiproject/鸿蒙单片机/tools/oled-probe/probe.bin
19:53:17.236 STOP place RuntimeError OPENOCD
19:53:17.236 STEP_FAIL
19:53:17.236 RECOVERY_BEGIN
19:53:17.243 CAPTURE_CLEARED
19:53:17.246 REC_ASSERT1 DHCSR=02010001
19:53:17.248 REC_ASSERT2 DHCSR=02010001
19:53:17.252 HALT_CLEARED_IN_RESET
19:53:17.410 DEASSERT_SENT
19:53:17.865 FINAL1 DHCSR=03010000
19:53:17.867 FINAL2 DHCSR=01010000
19:53:18.131 FINAL3 DHCSR=01010000
19:53:18.134 FINAL_VC_CORERESET=0
19:53:18.134 CORE_RUNNING
19:53:18.134 RECOVERY_END
19:53:18.134 shutdown command invoked
19:53:18.143 EOF
19:53:18.144 OPENOCD_EXIT 0 elapsed 1.55
[1688ms · external · exit 1]
```

</details>

---

## OLED-01 · 20 针排线补证 · 2026-12-29 19:46:54 北京时间

**可以预告一次有条件的复位下连接窗口，不能直接放行装载和看屏。** 执行总裁转达总裁已核完整 20 针排线方向及插接，人已在板旁，可协助确认恢复。[到期表](../../DUE_CHECKS.md)仍空。现阶段保持运行，等执行总裁提前通知并明确开窗。累计实质输入 3，含写入回读计 30/70，第 60 次停新，无直属或在途。

- [板图第 4 页](../../资料/4.%20硬件资料/M4-NLEHM-V10_X.pdf)逐项核对端子编号、线段和同名网络。J4 第 15 脚 nRST 通向 STM32F407 第 25 脚 NRST，RST4/RST 按键接同网，R30 47 kΩ 上拉到 V33，C40 标 104/25V。J4 第 3 脚 JNTRST 另用。[教程 PDF 第 24 页](../../资料/OpenHarmony系统开发实验教程.pdf)指认红色复位键。按键能绕开主机、USB 与 SWD 发出复位请求，但与探针共用复位线。未核电气导通、探针能否拉低和释放、按键实际效果。
- Windows 现有 xPack OpenOCD 只以 `noinit` 读取帮助和解析配置，禁用 gdb、tcl、telnet，显式 shutdown。回显 `st-link`、`swd (dapdirect)`、`srst_only separate srst_nogate srst_open_drain connect_assert_srst`、`adapter srst delay: 100`、工作区 `0x00000000`、Flash bank 数 0。显式 USB 后端的复核亦成功。19:46:54 进程数 0。未 init、未发硬件指令。帮助仅提供线控制，未列该驱动的 NRST 电气回读。单独读 MCU 也无法证明探针能驱动 NRST，不再走旧失联路线。当前尚未实施独立计时或验证硬件恢复。
- **窗口入口**　由执行总裁确认现场已辨认红键和可观察的原程序正常迹象，约定外部独立计时、失联联络及恢复分工，接管前即有人计时，不等亮屏开始。明确若探针持续拉低或复位捕获未解除，普通按键不能保证恢复，超出现有授权立即报上级，禁止擅自断电、拔线。没有可接受的失联处置条件则暂不开窗。
- **单次判据**　仅在通知后使用上述硬件复位下连接方案，沿用现有探针、目标与已审 BIN，禁默认 F4 脚本。须有实际复位及释放证据（目标复位状态变化、退出复位后停核及身份一致，不能仅凭 reset_config 文本），确认获准的复位停核、临时复位捕获已解除且回读可靠，并满足下节独占与冲突检查。未通过不装载。无重试、无改回软复位试探。满足全部条件且时窗覆盖才可继续，一次观察从程序运行起约 35–40 秒，独立计时不依赖 OpenOCD 或屏测程序。
- **退出**　接管前无动作则不额外复位。已触及复位或暂停，发生错误立即停止测试，优先在可控会话撤销临时捕获和停机、释放复位并按授权复位运行原程序，核对 DHCSR 运行迹象和现场表现。若 SWD 失联，只有确认复位线已释放、无复位捕获且收到协调指令，才由现场按授权用红键一次恢复。若线被拉低、捕获未清或恢复无法确认，停止并报异常，不反复操作。退出进程不算恢复。实物颜色、运行和恢复仍 UNTESTED。

---

## OLED-01 · 观察窗口前复核 · 2026-12-29 北京时间

**暂不开窗。** SWD 无稳定接管证据，失联后的独立超时和复位恢复路径尚未落实。最近一次目标状态仍截至 19:35:20，未见待恢复停机。颜色、完成字和恢复均 **UNTESTED**。本轮仅查 Windows 枚举、进程名、文件和本地资料，未启动 OpenOCD，未向探针或 M4 发命令，无暂停、复位、装载或测试。

- 二号 `01a2c196-5524-7db3-8696-feb20aaa6a62`，直属执行总裁 `01a2c198-fb0f-7ee0-a9d4-228ec23c7291`，[总账](../../TASK_LEDGER.md)已核。先查及复查[到期表](../../DUE_CHECKS.md)均无登记项。无直属或在途，未增员。实质输入 2，含本次写入与回读按外层保守计 24/70，60 停新。
- 19:43:03 Windows `Get-PnpDevice -PresentOnly` 仅 1 个 0483:3748，`OK USBDevice CM_PROB_NONE STM32 STLink`。限定 OpenOCD、ST GDB/编程工具、arm-none-eabi-gdb、st-util、Keil 等名称的 `Get-Process` 匹配 0，不保证独占。19:43:59 `Get-PnpDeviceProperty` 报 LastArrivalDate=2026-12-29T17:46:58.3910800+08:00，LastRemovalDate 不可用。未见故障窗口重新枚举证据，无法排除瞬断或板端问题。
- `Get-FileHash -Algorithm SHA256` 与前任、[三号静态复审](03-review.md#L59)对应记录一致。BIN 1440 B，`50393D988776B6763EF661F7698CFB73574C2A0B7C89C7607BD7CF51B37DB5E9`。OpenOCD `10567F01D37C66A0975537960D66E61F7B4E2A17EB2C9637E2C2CBC569F70C79`。以上两次 Windows 查询均成功。

### 现场证据校正与阻塞

1. 前任原始输出保留在下方。25 kHz 已报 `Failed to write memory at 0xe00fffec`、`Examination failed`、外层退出 1。收尾的三次失败**日志地址**是 `0xe000ed0c`（AIRCR），成功行是 `e000ed08 = 20000e00 try0`（VTOR）。此前概述写成 VTOR 三次失败，原始摘录无法支持该归因，也不能由此推断 AIRCR 禁写、保护或已发生复位。两次 DHCSR=0x01010001 仅支持当时有指令执行且调试已使能。地址按本地厂商包 `device/soc/STMicroelectronics/STM32F4XX/sdk/Drivers/CMSIS/Core/Include/core_cm4.h` 第 444–445、1554–1561、1939–1945 行核对。流式 slice 不支持 -:范围，改用 tar.exe -xOf 管道内置 rg 成功。
2. [ST-LINK 配置](../../tools/toolchain/flash/xpack-openocd-0.12.0-7/openocd/scripts/interface/stlink.cfg#L7)所列旧版限制未覆盖已识别的 V2J29S7。前次 `reset_config none` 未建立外部复位兜底。SYSRESETREQ 依赖调试链能访问 AIRCR。[通用 F4 脚本](../../tools/toolchain/flash/xpack-openocd-0.12.0-7/openocd/scripts/target/stm32f4x.cfg#L50)定义 Flash/OTP、工作区及检查后修改低功耗调试和看门狗冻结位的钩子，继续排除。低功耗时钟、引脚复用、供电或布线都未证实为根因。无新增物理改善证据，停止在主机侧，不重复扫速、HLA、DAP 或 cortex_m 检查。
3. [RM0090](../../资料/5.%20芯片手册/M4/STM32F4芯片数据手册.pdf)第 105、1246、1255、1259–1261 页说明 NRST 与软件复位来源、SWD 复用、低功耗时钟和调试状态保留。系统复位不清除 DHCSR、DEMCR 等调试寄存器。若 C_DEBUGEN 与 VC_CORERESET 同时置位，按复位仍可能停核。前次 C_DEBUGEN=1，DEMCR 未知。不能将同链路 reset run、结束调试进程或单按复位视作已恢复。
4. [start.S](../../tools/oled-probe/start.S#L37)及[probe.c](../../tools/oled-probe/probe.c#L145)表明两轮正常名义等待 30.95 秒另加写屏，正常与异常最终均进 WFI，无自动回原程序。三号 6 PASS 仅覆盖静态项。未见已验证、独立于调试进程且覆盖失联的到时恢复措施。

### 最少现场确认和后续判据

- 请执行总裁协调现场先目视核对[原理图第 4 页](../../资料/4.%20硬件资料/M4-NLEHM-V10_X.pdf)。确认 J4 方向、参考电压、共地、7 脚 SWDIO/PA13、9 脚 SWCLK/PA14、15 脚 nRST 是否实际接到探针，排线有无松动，能否辨认 RST4/RST 键并有人值守。只确认现状，不按键、不带电改线、不改 BOOT 或断电。
- 现场有新增依据后才评估单次最小无接管核查，核对身份、运行和复位捕获状态。任何访问异常、保护或不符即停，不重试。独立计时和失联恢复责任人须在接管前落实，覆盖接管中途故障；确认调试捕获已解除并能复位运行，捕获不能解除时停止并报上级，未获另批不做断电重启。
- 待执行总裁明确看屏时窗。窗口内仍须验证复位停核后特权 Thread、无活动异常、DMA/看门狗/MPU 无冲突、SRAM 独占和零工作区，再沿用已审镜像并核对 1440 B。观察计时从运行开始，独立于程序与 OpenOCD，按授权约 35–40 秒到时或异常优先恢复，不为取证暂停亮屏。核对内核运行及原程序可见恢复迹象，未证实则单报。禁止读取业务或原固件、擦写 Flash、解锁、改保护或驱动、串口、主动联网及摄像头。

---

## HANDOFF · OLED-01 · 2026-12-29 19:35:20 北京时间

**执行受阻，未启动屏测。** 身份与镜像一致，SWD 间歇出错，正式接管前退出。没有发出暂停、复位或装载 SRAM 命令。事后状态指示原程序仍在执行。实物颜色、完成字与测试后复位恢复 **UNTESTED**，不可按程序成功或面板故障结案。

- 本项目 `13f6694b-4fdf-4d59-8a3a-aedcd7209108`。直属执行总裁 `01a2c180-de40-76b2-9f34-bdcd901210cf`。本任 `01a2c16f-02a7-7aa3-b642-fd059cf3c741`，实质输入 5 次，工具第 60 次停新，第 61 次仅做异常后收尾状态确认，第 62 次查席，第 63 次落盘。未增员，无直属人员或在途。最近项目列表按 ID 去重 5 席，含三号复审员，换班预计 6/16。[总账](../../TASK_LEDGER.md)由执行总裁维护，[到期表](../../DUE_CHECKS.md)无登记事项。
- 总裁已允许 Windows 使用现有 ST-LINK 对该 M4 做一次临时 SRAM 屏测，观察约 35–40 秒后复位恢复。原固件可能自行联网。禁止擦写 Flash、读取业务或原固件、改保护/驱动、打开串口、主动联网、启用摄像头。未动 BOOT。无待恢复的已暂停设备，无活动调试会话。禁止未经协调重复接管，接班先只读回述，由执行总裁协调观察时间与三号复审结论。
- 后续关键缺口是确认 SWD 可稳定接管并可靠复位恢复。身份偶尔可读并不足够。检查是否有低功耗、排线/接地或复位线条件影响，均只是候选原因。遇访问失败、保护或复审不安全结论停止，不能强制解锁。禁止以读 Flash 或停在亮屏中的方式取证。软件完成不能代替肉眼观察。

### 换班回执 · 旧任第 69 次工具封箱

- 第 64 次建立同项目接班二号 `01a2c196-5524-7db3-8696-feb20aaa6a62`，第 65 次置顶成功。第 66 次核得首轮 `01a2c196-560a-7ce1-a3d8-874b3b1b7c65` 已完成。新任 1 次实质输入，自报工具 5 次，已准确回读未接管、核查状态、禁止重复测试和到期边界。无人持有探针会话。
- 第 67 次按项目 ID 查近期列表及置顶，合并可见 5 席，含交接双方。已在本对话向直属执行总裁列明双方完整 ID。第 68 次原二号 `01a2c16f-02a7-7aa3-b642-fd059cf3c741` 取消置顶返回 pinned=false，新任保留置顶。第 69 次仅更新本岗记录及回读。旧任 5 次实质输入，停止调用。归档仍待旧任结束、直属上级回收结果和核验全部历史，未自归档。
- 现场最终证据截止 19:35:20。C_DEBUGEN 从 0 变为 1，未进一步改寄存器。没有装载程序或待恢复停机。实际屏测未完成。后续只由接班人按执行总裁协调的现场时窗处理。

### 执行窗口证据

已读[现场说明](../../tools/oled-probe/README.md)、[汇编](../../tools/oled-probe/start.S)、[程序](../../tools/oled-probe/probe.c)、[链接脚本](../../tools/oled-probe/sram.ld)、[报告](../../tools/oled-probe/report.txt)和[复建记录](../../tools/oled-probe/roundtrip.txt)。opi 复建报告退出 0。Windows 19:31:34 用 Get-FileHash 和字节读取核对，随后探针桥接每次均复核 BIN、前四字和 OpenOCD 摘要。BIN 为 1440 字节，SHA-256 `50393d988776b6763ef661f7698cfb73574c2a0b7c89c7607bd7cf51b37db5e9`。唯一装载区 0x20010000–0x2001059F，MSP 0x20018000、Thumb 入口 0x20010201、异常 0x2001022F。状态地址 0x20017000，正常 0x600D，时钟/定时异常 0xE001/0xE002，异常处理 0xDEAD0000 或上 IPSR。本次未读写该状态字。

Windows 经 fastsh 调用项目自带 xPack OpenOCD 0.12.0+dev-02228-ge5888bda3-dirty。仅用调试器通道，禁用 gdb、tcl、telnet 监听，显式选择 ST-LINK 0483:3748、SWD、reset_config none。未加载默认 F4 脚本，不建 Flash bank。探针 V2J29S7，目标电压约 3.23–3.25 V。以下摘录来自本对话命令输出，未保存原程序或业务数据。

| 北京时间 | 通道及结果 |
|---|---|
| 19:32:24–19:33:10 | 950/100 kHz 直接 DAP 初始化失败，记录 SWD_DP_WAIT、STLINK_SWD_AP_FAULT。初次 HLA 目标类型不兼容，改 cortex_m 后 100 kHz 识别 M4 r0p1，检查 DHCSR 等仍失败。1800 kHz HLA 检查失败。25 kHz MEM-AP 可枚举，但连续身份读取有错。各组外层退出 1。 |
| 19:33:34–36 | 25 kHz MEM-AP 只读，退出 0。SWD DPIDR 0x2BA01477，DBGMCU_IDCODE 0x101F6413 读到两次（第二次重试一次），CPUID 0x410FC241。低 12 位 0x413 与本板系列相符。原 VTOR 0x20000E00，DHCSR 0x03010000、0x01010000。 |
| 19:34:45–46 | 已先发看屏提示。25 kHz cortex_m 配置，工作区大小 0，预设异常后 reset run 和外层恢复。检查报错见下。未达到 TAKING_CONTROL、SRAM_MATCH_1440 或 START_PATTERNS。OpenOCD 捕获异常后退出 0，外层正确判为退出 1。没有暂停，不额外复位。 |
| 19:35:18–20 | 25 kHz MEM-AP 异常后只读，退出 0。DHCSR 两次均为 0x01010001，S_RETIRE_ST=1、S_HALT=0、S_LOCKUP=0，C_DEBUGEN=1。第一次 VTOR 读取三次失败，随后读到 0x20000E00 与接管前一致。表明内核有指令执行，未证明全部业务功能正常或调试使能位已还原。 |

```text
Info : SWD DPIDR 0x2ba01477
Info : [oled.cpu] Cortex-M4 r0p1 processor detected
Info : SWD DPIDR 0x2ba01477
Error: Failed to write memory at 0xe00fffec
Error: [oled.cpu] Examination failed
Warn : target oled.cpu examination failed
Error: Target not examined yet
STOP failed to read memory
shutdown command invoked
ocd_exit 0
[1138ms · external · exit 1]

CLOSURE_STATUS_ONLY
e000edf0 = 01010001 try0
Error: Failed to read memory at 0xe000ed0c
Error: Failed to read memory at 0xe000ed0c
Error: Failed to read memory at 0xe000ed0c
e000edf0 = 01010001 try0
e000ed08 = 20000e00 try0
```

---

## OLED-01 · 2026-12-29 北京时间 · 通路核查

**阶段结论**　Windows 已识别 ST-LINK 和独立串口桥。板主确认该探针对应本板。SWD 与 MCU 的实际连接、芯片身份、屏幕显示、复位恢复均为 **UNTESTED**。已获临时测试与恢复批准，按执行总裁指令等待镜像和时间窗口。本阶段未向探针或目标发调试命令。

- 本岗 `01a2c16f-02a7-7aa3-b642-fd059cf3c741`，现唯一直属执行总裁 `01a2c180-de40-76b2-9f34-bdcd901210cf`，见[总账](../../TASK_LEDGER.md)。本线打工人及在途均 0，未增员。[到期表](../../DUE_CHECKS.md)无登记事项，本轮时窗尚未指定。
- 本对话已收 4 次实质输入（接任、换岗、OLED 现场、分阶段授权）。前两轮实际工具累计 23 次，OLED 核查至本次写入前累计 48 次，含写入及回读合计 50/70（外层调用另计 34 次，不相加）。管理层第 60 次停新，第 70 次封箱。现场执行需为恢复和移交留足余量。
- 原 CC1 测试记录仍保留。按[总账](../../TASK_LEDGER.md)更新独立结论为 CC1-R1 静态复审 FAIL，F1–F6 未结，和 OLED-01 分开处理。

### 现场证据

| 北京时间 | 只读方法与结果 | 界限 |
|---|---|---|
| 19:22:48、19:25:35 | Windows `Get-PnpDevice -PresentOnly`、`Get-PnpDeviceProperty`。STM32 STLink `0483:3748`，USBDevice，STMicroelectronics WinUSB 1.1.0.0，oem98.inf。CP2102 `10C4:EA60`，Ports COM7，silabser 11.5.0.417。两者均 OK、问题码 0。 | USB 识别成立。未打开 COM，不用 COM7 加载镜像。探针固件、目标电压、排线及 SWD 尚未实证。 |
| 19:24:19 | 复用连接池 opi（当次解析 opi-korea），只读 sysfs 的 USB VID、PID、类、接口及设备节点，退出 0。仅见 1a40:0101 及 Linux 根集线器，均为类 09。无 ttyUSB、ttyACM 或 hidraw，仅见 ttyS9（660 dialout）。 | 无 USB 探针或串口桥证据。ttyS9 未知连接，未打开。PATH 未见 OpenOCD、ST-Link 工具、CubeProgrammer CLI、pyOCD 或 ARM GDB。opi 用于一号编译，探针在 Windows。 |
| 19:25–19:26 | 查安装项、PATH、项目工具目录与文件元数据。项目有 [xPack OpenOCD 0.12.0-7](../../tools/toolchain/flash/xpack-openocd-0.12.0-7/README.md)、libusb-1.0.dll 1.0.29.11953、arm-none-eabi-gdb.exe。OpenOCD 可执行文件 SHA-256 为 `10567F01D37C66A0975537960D66E61F7B4E2A17EB2C9637E2C2CBC569F70C79`。 | 已确认文件存在，未启动调试器。未在所查安装项和 PATH 发现厂商 CLI。升级软件不用于本任务。 |

[探针配置第 7–20 行](../../tools/toolchain/flash/xpack-openocd-0.12.0-7/openocd/scripts/interface/stlink.cfg#L7)列出 0483:3748，V2J24 以前的 V2 不支持 dapdirect。PnP 驱动版本不代表探针固件版本。[默认 F4 配置第 84–92 行](../../tools/toolchain/flash/xpack-openocd-0.12.0-7/openocd/scripts/target/stm32f4x.cfg#L84)在 examine-end 修改低功耗调试和看门狗冻结寄存器，另有 reset-init 时钟配置。写调试寄存器本身不能证明会停核，但现有离线资料不能保证实际探针初始化全程无暂停、无复位。因此暂缓连接，不用默认配置试探，不升级、不解锁、不改保护。

### 执行窗口内的通路与恢复条件

1. [M4 原理图 PDF 第 4 页](../../资料/4.%20硬件资料/M4-NLEHM-V10_X.pdf)的 J4 为 2×10 调试口。7 脚 JTMS 对 PA13/SWDIO，9 脚 JTCK 对 PA14/SWCLK，15 脚 nRST。核对目标供电、参考电压与共地。[教程 PDF 第 14、17、24 页](../../资料/OpenHarmony系统开发实验教程.pdf)区分 CP210x 和外接烧写器，教程烧写流程不适用。J3 是 OLED。PB2/BOOT1 经 R26、T_MISO、R61 接 OLED D/C，不能将它固定拉高来做屏测。
2. [RM0090 第 55–57、1246、1249、1254 页](../../资料/5.%20芯片手册/M4/STM32F4芯片数据手册.pdf)说明 SRAM、启动选择、SWD 与 AHB-AP。SWD 允许在不改变启动选择的前提下访问内部 SRAM。**保持 JP1 原位，无需用户调 BOOT**。BOOT0 为低时从主 Flash 启动，BOOT1/BOOT0 同为高才是引脚选择 SRAM 自举。切换跳帽不会把镜像装进 SRAM。
3. 获时窗后，先以最小访问核对 Cortex-M4 CPUID、只读 DBGMCU_IDCODE（0xE0042000 低 12 位预期 0x413）。该值由 F405/407/415/417 共用，结合板型资料和总裁确认判断，不单凭探针 VID/PID、SWD 端口 ID 或 0x413 认定具体料号。不符、保护阻止或不能安全控制时停止，不读业务区。
4. 核对一号交付的精确镜像、摘要、段范围、向量表、栈和 Thumb 入口。F407 普通 SRAM1/2 为 `0x20000000–0x2001FFFF`，共 128 KiB。排除 CCM、Flash、OTP、选项字节和外部存储。仅在执行窗口按授权暂停及复位停核，将已核镜像加载至指定 SRAM，核对本次载入范围，按镜像配置 VTOR、MSP 与 PC 后运行。禁用擦写、烧录、解保护与主动联网，禁止访问现有业务数据。
5. 由现场观察屏幕，不开摄像头。进入接管后即使诊断失败也优先恢复。解除临时调试停机条件，保持原 BOOT 设置，复位运行原 Flash 固件，核对内核运行和可观察恢复迹象后断开。原 RAM 运行上下文不保留，不能宣称复位已擦净 SRAM。原固件可能自行联网，不发联网命令。未见恢复证据时单列异常，禁止烧录补救。

---

## 历史快照 · 前次换岗


**2026-12-29 北京时间，换岗文档核对，待独立复审。** 范围为鸿蒙单片机项目 `13f6694b-4fdf-4d59-8a3a-aedcd7209108`，根目录 `E:/Aiproject/鸿蒙单片机`。本轮仅核对本地项目文档，未刷新主机、端口、板卡或桌面状态。

### 换岗时责任与计数

- 本岗 `01a2c16f-02a7-7aa3-b642-fd059cf3c741`，当时直属上级为执行总裁 `01a2c170-48fd-7753-842d-6a8fcb7d97ac`。负责 opi 环境、串口与硬件现场、获准的只读取证和到期复核。研发、自测归一号，独立判定归三号，跨线事项报执行总裁。
- 原技术秘书 `01a2c117-8edb-7c71-8b82-cd2f6e4b5e8f` 已交接归档。本对话保留轮次，换岗指令为第 2 次实质输入，未达到归档所需 3 次。写入本条前可见外层工具调用 13 次（上轮 7、本轮 6），内部实际工具调用 21 次（上轮 15、本轮 6），分别计数，含核验和归档。平台总计未另查。按[章程 §4–5](../../AGENTS.md#L26)管理层 60 停新、70 封箱。
- 直属打工人 0，在途 0。按[总账在任表](../../TASK_LEDGER.md#L14) 19:00 交接快照，项目可见 5/16、管理置顶 4，计入三号获批复审名额后按 6/16 预留。此名额不属本线。
- [定时复核表](../../DUE_CHECKS.md)无已登记到期或待执行事项，GUI 与实板均未排期。其他项目的 OPI-05 不纳入本岗。启动、唤醒及执行总裁或二号换班先核表，查北京时间、实际提醒目标、既有结果和执行人。只按获准的只读命令及判据取证，由三号复审、执行总裁汇总。提醒本身不能证明执行。

### 构建入口与原技术秘书的既有测试

| 证据 | 文档记录 | 适用范围 |
|---|---|---|
| [工具链当前入口，12 月 29 日第 3–17 行](../../docs/TOOLCHAIN_SETUP.md#L3) | 唯一鸿蒙编译机 `opi`，Ubuntu 22.04 ARM64。远端入口 `~/ohos-nlef407/build.sh`，对应本地 `tools/toolchain/opi_build_nlef407.sh`。OpenHarmony v4.0、源码 hb、Python 3.10、Arm GNU 14.2.Rel1、GN 2677、Ninja 1.10.1。 | 目标 `nlef407@newland` LiteOS-M。GN 1000 低于要求 1714。12 月 28 日 WSL 等旧路径仅为历史记录。未验证今日主机可达性或快照一致性。 |
| [工具链历史构建](../../docs/TOOLCHAIN_SETUP.md#L13) | 仅示例配置。干净构建 665/665、增量 24/24、主机算法 88/88。BIN 527,452 字节，HEX 回转一致，未定义符号 0。HUKS 依赖声明有警告，未阻断链接。 | 既有固件构建记录。未烧录，不能证明板上运行版本或 CC1 板端服务已交付。 |
| [图谱验证记录](../../docs/codegraph/verification.txt#L26)与[回传核对](../../docs/codegraph/verification.txt#L128) | opi 脱敏副本，Python 3.10.12、Clang 14，8/8，退出码 0。433 节点、1,601 关系，3 份产物摘要一致。 | 总账记载静态图谱复审 PASS。硬件时序未验。 |
| [第一阶段测试报告](../../tools/serial-config/TEST_REPORT.md#L3)与[原始输出](../../tools/serial-config/TEST_REPORT.md#L45) | 连接池目标 opi 当时解析至 opi-cf。Linux aarch64、Python 3.10.12，隔离目录 `/tmp/ccsim.aMXKYSyT`。离线测试 15/15，模拟丢 ACK 后重试 1 次，版本 1，联网调用 0，合并退出码 0。总账记载 9/9 文件摘要一致。 | [CC1 sim-v1](../../protocol/serial-config/README.md#L5) 仅进程内存回环，模拟口令只记布尔值。保存与模拟联网分离。未构建鸿蒙、未部署、未测真机。模拟交付待独立复审。 |

获准更新时，连接池仅同步[当前入口列明的输入](../../docs/TOOLCHAIN_SETUP.md#L13)至 `/home/orangepi/ohos-nlef407/input/`，保持相对路径，排除真实设备头、含密产物、stubs 和旧输出。日志目录为 `~/ohos-nlef407/logs/`，产物位于 `~/ohos-nlef407/openharmony-v4.0-release/out/nlef407/nlef407/`。镜像含构建时间，核对同批 `SHA256SUMS`。本轮未访问这些路径。

### 现场只读事实

[设计草案第 9–21 行](../../docs/OFFLINE_SERIAL_CONFIG_DESIGN.md#L9)记录 2026-12-29 17:50:18 北京时间的 Windows 枚举。仅见 COM7，PnP 为 Silicon Labs CP210x USB to UART Bridge，状态 OK，CIM 错误码 0，注册表映射 `\Device\Silabser0`。当时未打开、读取或写入串口。

[硬件资料](../../docs/HARDWARE_CONSTRAINTS.md#L19)描述 ST-LINK 虚拟串口，与该次枚举桥接器不同。CIM 的 MaxBaudRate 9600 仅为驱动字段。USART1（PA9 TX、PA10 RX）115200 8N1、无流控是文档候选参数。实际速率、接线与共地、电平、复位线、独占可用性、板端身份、运行镜像和既有联网状态均未知。不得盲发探测、切换 DTR/RTS 或自动复位。

### 未验事项与阻塞

| 项目 | 状态与缺口 |
|---|---|
| [Windows GUI](../../tools/serial-config/TEST_REPORT.md#L74) | **UNTESTED**。原远端环境缺 Tkinter 和图形测试条件，只测字段转换及静态结构。Tkinter 窗口、中文、高 DPI、COM 选择与禁用提示、按钮和对话框未实跑，未打包。须另获 Windows 交互验收授权。 |
| [板端配置服务](../../TASK_LEDGER.md)与[实板验收](../../docs/OFFLINE_SERIAL_CONFIG_DESIGN.md#L278) | **UNTESTED**。板端服务仍为草案，模拟档禁止接实板。烧录、串口 READY 与认证握手、物理确认、配对加密、防重放、USB 拔插、A/B 持久化、断电恢复、重启回读、回滚及按键、OLED、告警与采样时序均无实板证据。 |
| [网络静默与独立联网验收](../../docs/OFFLINE_SERIAL_CONFIG_DESIGN.md#L284) | **UNTESTED**。零模拟调用无法证明 STA、ESP 或射频静默。真实关联、DHCP、恢复及 MQTT 另需联网批准。离线保存不触发联网。 |

**授权边界**　此次仅写本台账。未授权主机访问、同步、编译测试、开端口、实板读写、复位、烧录、联网、GitHub 或增员。不得读取真实凭据，禁止本机及 WSL 编译测试、强制触发、擅自重启或改安全策略。历史记录不增加授权。后续依[章程 §7](../../AGENTS.md#L44)和执行总裁下达的获批范围办理。
