# NOH-MI 开发板规格｜M4-NLEHM-V10

**先区分设计规格和运行快照。** 下表按厂商资料与工程配置整理；只有“实测”来自这次串口。硬件装配、当前镜像版本和外设功能未通过串口逐件验证。

来源：[参＝硬件参数](原始资料/鸿蒙轻设备硬件参数.docx) · [引＝引脚表 Sheet1 行号](原始资料/Openharmony轻设备_IO引脚分配表.xlsx) · [图＝原理图页码](原始资料/M4-NLEHM-V10_X.pdf) · [教＝实验教程页码](原始资料/OpenHarmony系统开发实验教程.pdf) · [工＝工程硬件约束及厂商源码摘录](../../docs/HARDWARE_CONSTRAINTS.md) · [实测＝串口记录](../live/live-probe-2027-01-01.md)。

| 项目 | 参数与使用边界 | 来源 |
|---|---|---|
| 开发板 | 新大陆 NLE-liteos 鸿蒙轻设备开发套件 NOH-MI，M4-NLEHM-V10；图纸 M4-NLEHM-PAGE0～6 Rev1.1 | 参、图1–7、工§1 |
| 工程目标 | `product=nlef407`，OpenHarmony v4.0-release LiteOS-M，工程标注内核 3.1.0；非本板版本回读 | 参、工§1 |
| 主控与时钟 | STM32F407ZGT6，Cortex-M4F 168 MHz；晶振 8 MHz、RTC 32.768 kHz | 参、引116、图2/4、工§1 |
| 片内存储 | Flash 1024K；参数表写 SRAM 196K，待核。实测 `free` 的 1 MiB 是系统内存池，不能替代片内容量 | 参、实测 |
| 外扩存储 | SRAM 1024K IS62WV51216（NE3）、NOR 16M M29W128（NE1）；U5/U6 图示为星号。SPI Flash 16M W25Q128FV；24C02 EEPROM（按型号推算 256 B）。K/M 沿用资料，不推定焊装或 NAND | 参、引52/59/110、图2/4 |
| 供电与负载 | DC 12 V / 1 A → 5 V（图上计算值 5.2 V）→ 3.3 V；PA8 高电平开启 5 V 风机 MOS | 参、图2–4、引12 |
| I²C1 | PB8 SCL、PB9 SDA，4.7 kΩ 上拉至 3.3 V，工程 200 kHz；7 位地址：SHT31-DIS `0x44`、LIS2DH12 `0x19`、NFC Type 2 `0x55`；另有 24C02 与音频控制，地址未核 | 参、引28–29、图2/4、工§4 |
| OLED | 1.3 英寸，工程按 128×64、SSD1306 兼容、模拟 SPI。SCK PB0、MOSI PF11、RST PB1（驱动未用）、D/C PB2、CS PC13；PB2 复用待核 | 参、引20–22/49/95、图2/4、工§6 |
| SPI1 | SCK/MISO/MOSI/CS＝PB3/PB4/PB5/PB14；PB3、PB4 与 JTAG 复用，区别于 OLED 模拟 SPI | 引23–25/34 |
| 按键与灯 | 复位键；KEY0/1/2 为 PA0（唤醒）/PE2/PG6，按下低有效。红色电源灯、蓝灯 PF10、暖白灯 PF9（TIM14_CH1） | 参、引4/70/93–94/106、图4、工§3 |
| 蜂鸣器 | MLT-5020，工程按 PF8（TIM13_CH1）PWM 驱动；旧文另有 PB8 记述，与 I²C 占用冲突，不直接试驱 | 参、引92、图4/5/7、工§5 |
| 音频 | I²S，U16 标 WM8978，另见 WM8979；3.5 mm 耳机、喇叭、MIC | 参、图2/5/7、引28 |
| 无线网络 | ESP8266 ESP-12F，2.4 GHz STA/AP；USART3 TX/RX PB10/PB11，PG15 复位 | 参、引30–31/115、图5–6、工§7 |
| 以太网 | LAN8720A，RMII、RJ45、10/100 Mbps。实测仅回环接口，不代表物理接口缺失 | 参、图5–6、实测 |
| 控制台 | USART1 PA9 TX / PA10 RX → CP2102 → Micro USB。实测 COM7、Silabser0、115200 8N1；不可按旧文视作 ST-LINK 虚拟串口 | 引13–18、图4、实测 |
| 调试 | J4 JTAG；SWD PA13 SWDIO、PA14 SWCLK。教程使用 ST-LINK，不证明板载 | 引13–18、图4、教2/4 |
| 采集 | 光敏 LXD_GB5_A1E PF7 ADC3_IN5；扩展 PC0 ADC123_IN10；资料列人体红外、火焰、可燃气扩展 | 参、引36/91、图4 |
| J6 与串行扩展 | 2×7，1 ADC / 2 PWM（仅明确 PC7 TIM3/8_CH2）/ 1 UART / 1 I²C / 4 复用 GPIO。UART5 PC12/PD2、RS485 UART4 PC10/PC11 与 PG8 RE；PA11/PA12 USB 或 CAN | 参、图4、引15–16/43/46–48/54/108 |
| 光耦隔离 I/O | 旧文列输出 PB5/PB13/PF0–PF2、输入 PA3–PA7/PC4/PC5；未由本套图纸确认，不据此接入外部电压 | 工§3.2，参、图1–7 未证 |

## 未证实项

- SRAM 数字、外扩焊装、音频型号、OLED 控制器和实际分辨率、NFC 后缀、PWM 路数、复用引脚和隔离接口见[冲突与核对表](conflicts.md)。
- 仍需核对板载 ST-LINK、具体镜像、出厂案例及网络资料包。接口和任务名称不能代替外设功能测试。
