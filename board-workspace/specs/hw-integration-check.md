# 固件集成外设核对

## 结论摘要

针对当前集成快照，静态比对 20 项：11 项一致、3 项资料或 BSP 配置冲突、6 项待实板确认。**未发现新增 GPIO 抢占、I²C 同址、DMA 同流或存储窗口越界。** 三项冲突都涉及按键，并非已证实的 GPIO 争用。未编译、烧录或操作实板。

范围：17 个指定文件（两份服务头文件均已读）及相关实现。核对时 [BUILD.gn:8–16](../../firmware/BUILD.gn#L8-L16) 仍为旧源清单，不能把独立模块的检查等同于整机运行。

依据：图/引见[规格表](board-spec.md#L5)；BSP 指[厂商 v4.0 源包](../../资料/3.%20系统源码/openharmony-v4.0-release.tar.gz)内 `device/board/newland/nlef407/liteos_m/` 的同名文件；旧图指本地 `tools/toolchain/out/OHOS_Image.map`，不含本轮新模块。芯片资料：[AT24C02](../../资料/5.%20芯片手册/EEPROM/AT24C02.pdf)、[STM32F407ZGT6](../../资料/5.%20芯片手册/M4/STM32F407ZGT6.pdf) p.19–20。

|项目|结论|依据文件:行号|备注|
|---|---|---|---|
|OLED 页列|一致|[oled_fb.h:7–14](../../firmware/oled_fb.h#L7-L14)；[oled_fb.c:36–46](../../firmware/oled_fb.c#L36-L46)；[display.c:111–124](../../firmware/display.c#L111-L124)；BSP oled.c:422–423|128×64，页 0–7；发 0xB0+页、0x10、0x00，再从列 0 写 128 B，末列 127。BSP 0x20/0x02 选择页寻址。|
|OLED 总线及偏移|待实板确认|[board-spec.md:16](board-spec.md#L16)；BSP oled.h:11–34、oled.c:43–75,78–84,107–111|模拟四线 SPI，不占 I²C 地址。SSD1306 兼容是工程假设；厂商注释另称 SSD1106，清屏低列 02、定位强制置位，应用从 00 起；需查首末列是否缺失。|
|PB0/1/2 保护|一致|[include/app_config.h:115–119](../../firmware/include/app_config.h#L115-L119)；[display.c:117–121](../../firmware/display.c#L117-L121)；BSP oled.h:23–34|限定源码检索无新增直接 GPIO 配置。PB0 时钟、PB2 D/C 兼 BOOT1 仍由原驱动翻转，PB1 复位宏为空；并非三脚完全无电气活动。勿改启动上下拉。|
|共享 I²C1|一致|[include/app_config.h:76–97](../../firmware/include/app_config.h#L76-L97)；[wifi_manager.c:12](../../firmware/wifi_manager.c#L12),82；BSP hdf.hcs:157–168、wm8978.h:8|PB8/9，200 kHz；7 位地址 SHT31 44（备选45）、LIS2DH12 19、WM8978 1A、24C02 50、NT3H 55（均十六进制），互不相同。|
|EEPROM 地址/容量|一致|图4 U9；AT24C02 p.3,8；[config_store.c:5–6](../../firmware/config_store.c#L5-L6),35–39,66–85；[wifi_manager.c:12](../../firmware/wifi_manager.c#L12),25–34|A2/A1/A0 和 WP 画为接地，地址 0x50。32×8=256 B；两槽 0–111、112–223，余 32 B，未越界。写前确认实物、区域独占和保护。|
|EEPROM 页写|一致|AT24C02 p.5,8；[wifi_manager.c:19–22](../../firmware/wifi_manager.c#L19-L22),37–54；[config_store.c:71–89](../../firmware/config_store.c#L71-L89)|切到 8 B 边界；每笔延时 ceil(5 ms 对应 tick)+1，覆盖最大 5 ms；14 页倒序写，旧槽可能另加 4 B 失效写。|
|NFC 长度|一致|[include/app_config.h:92–97](../../firmware/include/app_config.h#L92-L97)；[nfc_ndef.h:8](../../firmware/nfc_ndef.h#L8)；[nfc_ndef.c:5–31](../../firmware/nfc_ndef.c#L5-L31),63–68；[provision_service.c:72–76](../../firmware/provision_service.c#L72-L76),105–125；BSP NT3H.h:8–22|0x55，寄存器 01–04，4×16=64 B 是应用窗口，不是标签总容量。TLV 文本最多 54 B、URI 56 B（指内容）；setup 总 23 B，控制台 URL 限 48 B、总 ≤56 B。|
|NFC 页写接入|待实板确认|[provision_service.c:14](../../firmware/provision_service.c#L14),76,125；[sensor_drv.c:283–341](../../firmware/sensor_drv.c#L283-L341)|服务传实际长度，快照中仅见外部声明和调用，旧驱动有读页、清空，未见记录写入实现。需核不足页补零、尾页清除与回读；旧读接口按整页写入缓冲，长度须为 16 B 倍数。|
|音频与串口 DMA|一致|BSP i2s.c:52–60,97–127,146；uart_hal.c:87–93；hdf.hcs:40–59；[board-spec.md:20–21](board-spec.md#L20-L21)|I²S2 使用 PC2/3/6、PB12/13，DMA1 Stream4 发、Stream3 收；ESP-12F USART3 PB10/11 的 RX 使用 Stream1。未见复用冲突；U16 型号仍待实物确认。|
|PCM 双缓冲|一致|BSP audio_dev.h:10、audio_dev.c:310–323；[voice_drv.c:29](../../firmware/voice_drv.c#L29),247–289,301–306；[audio_stream.c:240–266](../../firmware/audio_stream.c#L240-L266)|驱动动态申请 2×8192 B，16 kHz 双声道 PCM16，每缓冲 2048 帧 / 128 ms；取 1、2 预填，按状态取 0 回填，非两套 DMA。|
|环形缓存|一致|[audio_service.c:17–25](../../firmware/audio_service.c#L17-L25),43–62,393–398；[audio_stream.h:17–33](../../firmware/audio_stream.h#L17-L33)；[ima_adpcm.h:8–10](../../firmware/ima_adpcm.h#L8-L10)|静态环 16,384 B；最大块 16+512=528 B，默认预取 63×144=9,072 B。解码暂存 4096 B 已包含在流结构内。|
|外扩与片内余量|待实板确认|BSP main.c:42–43,139–144、target_config.h:74–78；旧图:8845–8847,17951–17963,18776–18788|BSP 启用 FSMC，配置 0x68000000 起 1 MiB 外部系统堆；静态环未指定外扩段。旧链接图不能证明新镜像余量或 DMA 实际地址，详见下方。|
|KEY0 极性|冲突|[board-spec.md:18](board-spec.md#L18)；图4 R14/R25/R57；[include/app_config.h:45](../../firmware/include/app_config.h#L45),112–114；[app_monitor.c:499–516](../../firmware/app_monitor.c#L499-L516)|规格一概称按下低。PA0/WK_UP 由 R25 100 kΩ 下拉，经 R14 接高，代码按高有效持续 2 s，与图一致。加速度 INT1 桥接 R57 标 NC，勿照旧文反转。|
|KEY1 实体键号|冲突|图4 R15/R17/R19/R20；引70/106；BSP hdf.hcs:7–15、gpio_driver.c:123–138|KEY1 网络为 PE2（GPIO 66），经 R20 接 KEY_1、R17 10 kΩ 上拉，按下低；图中该开关旁却标 KEY2/FN2，KEY_2→PG6 旁标 KEY1/FN1。核按键丝印，不能用配置表序号 2 当 GPIO 号。|
|输入上下拉|冲突|BSP hdf.hcs:13–15、gpio_driver.c:133–141、gpio_hal.c:85–93,117–129|HCS 声明按键上拉，HAL 却取 resource->mode 赋给 gpioPull；输入模式 0 实际传无上下拉。不能依赖内部上拉，核外部电阻与空闲电平。|
|KEY1 长按|待实板确认|[WIFI_PROVISION_DESIGN.md:107](../../docs/WIFI_PROVISION_DESIGN.md#L107)；[sensor_drv.c:460–468](../../firmware/sensor_drv.c#L460-L468)；[app_monitor.c:499–516](../../firmware/app_monitor.c#L499-L516),624–645|设计为独立长按 ≥3 s、松手再触发。当前监测路径仅见 KEY0，不能将 KEY1 功能算已接通。|
|暖白灯/蓝灯|一致|[include/app_config.h:106–111](../../firmware/include/app_config.h#L106-L111)；[sensor_drv.c:449–458](../../firmware/sensor_drv.c#L449-L458)；[app_monitor.c:463–470](../../firmware/app_monitor.c#L463-L470)|PF9=89，高有效；监测任务仅驱动暖白灯，不抢 PF10 系统灯。|
|风扇|待实板确认|[board-spec.md:14](board-spec.md#L14)；BSP hdf.hcs:7–16；[device_ctrl.c:19–20](../../firmware/device_ctrl.c#L19-L20),92–95；[CONSOLE_DESIGN.md:40–44](../../docs/CONSOLE_DESIGN.md#L40-L44)|PA8=GPIO 8，高有效 MOS，默认低。仅见逻辑输出，未见新增 PA8 写入；验证负载保护前保持禁用。|
|蜂鸣器|一致|[include/app_config.h:100–104](../../firmware/include/app_config.h#L100-L104)；[sensor_drv.c:386–424](../../firmware/sensor_drv.c#L386-L424)；BSP hdf.hcs:129–133|PF8 TIM13_CH1 / PWM1，周期 250000 ns、50% 占空即 4 kHz；不占 I²C 的 PB8。|
|倾斜/门磁|待实板确认|[include/app_config.h:87–90](../../firmware/include/app_config.h#L87-L90)；[sensor_drv.c:251–275](../../firmware/sensor_drv.c#L251-L275)；[app_monitor.c:353–369](../../firmware/app_monitor.c#L353-L369)；[board-spec.md:25–27](board-spec.md#L25-L27)|倾角仍来自 I²C LIS2DH12 三轴采样；本组代码和资料未定位独立门磁引脚，不能确认存在或接线。|

## 冲突与容量风险

1. **先核按键，再放行配网。** 区分网络名、面板编号、GPIO 编码；核实 PA0 空闲低、PE2 空闲高，分别验证 2 s 布防和 3 s 配网，排除上电误触。不要按旧表统一改成低有效。
2. **静态 RAM 与 DMA 分开算。** 片内为 128 KiB 普通 SRAM + 64 KiB CCM，另有 4 KiB 备份区，不能拿 196K 当连续 DMA RAM。旧图主 RAM 到 `0x2000D040`（含最小堆栈），理论剩 77,760 B；CCM 已用 `0xF014`，仅余 4,076 B，不能放 DMA 缓冲。
3. **主要静态增量估算 29,315 B。** 环 16,384 + 流结构预算 4,224 + 双帧 2×1,025 + 门户请求/响应 2,049+4,608（[display.c:8–14](../../firmware/display.c#L8-L14)、[oled_fb.h:11–14](../../firmware/oled_fb.h#L11-L14)、[provision_service.c:49–59](../../firmware/provision_service.c#L49-L59)、[portal.h:7–8](../../firmware/portal.h#L7-L8)）。按 32 位指针与 4 字节对齐推算流结构约 4,184 B；4,224 B 是 64 位布局预算，非目标机测量。
4. **不能据此保证余量。** 旧图减上述项目仅余约 48,445 B 的规划空间，未计静态 HTTP 客户端、上下文、对齐等。DMA 另向堆申请 16,384 B；若也落主 RAM 则仅约 32,061 B，勿重复扣除。任务栈与并发峰值另验（[audio_service.c:293–295](../../firmware/audio_service.c#L293-L295),380、[voice_drv.c:28](../../firmware/voice_drv.c#L28)、[audio_stream.c:184–187](../../firmware/audio_stream.c#L184-L187)）。若把静态环增至 64 KiB，额外 49,152 B 已超过此预算。须用最终链接图、分配地址及栈水位复核。
5. **总线时延。** 一次保存仅页写等待即约 70 ms 以上，NFC 逐页等待也可跨 50 ms 监测节拍；需核 I²C1 并发、断电回读与显示/采样时延。实板确认前，不覆盖原 EEPROM 或标签数据。
