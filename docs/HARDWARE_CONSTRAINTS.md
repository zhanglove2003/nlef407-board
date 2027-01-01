# 硬件约束事实表（NOH-MI / 新大陆 NLE-liteos 鸿蒙 M4 轻设备开发套件）

> 本文所有结论均从 `资料/` 原始资料提取，作为 `firmware/` 固件开发的唯一硬件依据。
> 标注「厂商源码」的项目来自 `openharmony-v4.0-release/device/board/newland/nlef407` 源码树；
> 标注「教程」的项目来自 `资料/OpenHarmony系统开发实验教程.pdf`；标注「原理图」的项目来自
> `资料/4. 硬件资料/M4-NLEHM-V10_X.pdf`；标注「引脚表」的项目来自
> `资料/4. 硬件资料/Openharmony轻设备_IO引脚分配表.xlsx`。
> **资料未明确给出的项一律以可配置宏实现并在代码注释中标注「需按实物核对」。**

## 1. 板卡与工具链

| 项 | 取值 | 依据 |
|---|---|---|
| 开发板 | 新大陆 NLE-liteos 鸿蒙轻设备开发套件（NOH-MI），原理图编号 M4-NLEHM-V10 | 资料目录 / 原理图封面 |
| 产品名（product） | `nlef407`（`vendor/newland/nlef407/config.json`） | 源码树 |
| SoC | STM32F407ZGT6，Cortex-M4F（`-mcpu=cortex-m4 -mfpu=fpv4-sp-d16 -mfloat-abi=hard`，`-DSTM32F407xx`） | 引脚表 + `liteos_m/config.gni` |
| 系统 | OpenHarmony v4.0-release 轻量系统 **LiteOS-M**（kernel_version 3.1.0） | `config.gni` / 源码包 |
| 交叉工具链 | `arm-none-eabi-gcc`（`board_toolchain_type = "gcc"`） | `config.gni` |
| 串口控制台 | USART1（PA9=TX / PA10=RX），经板载 ST-LINK 虚拟串口，**115200 8N1**，任务现场确认端口 **COM7**（教程截图为 COM3，属不同机器枚举差异） | 原理图第 2 页 + 教程 P22–P28 |
| 调试/烧录 | ST-LINK（SWD：PA13=SWDIO / PA14=SWCLK），ST-LINK Utility 烧录 `OHOS_Image.hex`（或 `.bin`） | 原理图第 7 页 + 教程 P25 |
| 出厂可选功能 | 板载 **MB-PAHOMQTT** 资料包 / **MB-LWIP-MACRAW** 资料包二选一；Wi-Fi 与以太网共用 lwIP，默认使用 Wi-Fi(ESP-12F) | 原理图第 6 页 |

## 2. 构建与烧录（教程 P22–P28）

```bash
# 1) 解压源码包，安装 hb / 工具链（教程第 1–2 章）
hb set            # 方向键选择 mini → newland → nlef407
hb build -f       # 全量编译，约 1 分 13 秒（教程实测）；产物在 out/nlef407/nlef407/
# 2) 产物：out/nlef407/nlef407/OHOS_Image.bin / OHOS_Image.hex
# 3) ST-LINK Utility → Connect → Erase Chip → Program Verify 烧录 OHOS_Image.hex → 复位
# 4) 串口助手打开 COM7，115200 8N1，按键复位后回车，输入 e <案例名> 运行案例
```

案例注册机制（厂商源码 `example/A0_e_shell_list/e_shell_list.c`）：
- 每个案例是一个 `struct E_SHELL_T`，通过 `AddNewExampleShellCmd(&task)` 加入 `e/example` 列表；
- `isAutoRun=1` 时在注册阶段自动 `osThreadNew` 以非阻塞方式启动（注意：*链表第一个节点*不会自动运行，`A0_e_shell_list` 先注册，因此后续案例可自动运行）；
- `e <name>` 阻塞运行，`ctrl+c` 后终止线程并调用 `exitTask`；`kill <task id>` 强制结束；
- 案例工程放在 `device/board/newland/nlef407/example/<目录>/`，并在 `example/BUILD.gn` 的 `module_group` 里追加目录名。

## 3. HDF 资源表（厂商 `liteos_m/hdf_config/hdf.hcs` 与 `device_info.hcs`）

| 服务 | serviceName | 说明 |
|---|---|---|
| I2C | `HDF_PLATFORM_I2C_1` | port=1，speed=200000（200kHz），`I2cOpen(1)` |
| PWM | `HDF_PLATFORM_PWM_1`（HDF 重映射为 `HDF_PLATFORM_PWM_0`） | TIM13_CH1，prescaler=84（1MHz 计数），`PwmOpen(1)` |
| GPIO | `HDF_PLATFORM_GPIO_0` | 逻辑索引 0..18 → PA/PB/… 映射见下表 |
| SPI | `HDF_PLATFORM_SPI_0`（MSIC 模式） | 用于 SLCD1.8（本工程未用） |
| UART | USART1 / USART3 等 | USART1 为调试控制台，USART3 接 ESP-12F（PB10/PB11） |
| ADC | `HDF_PLATFORM_ADC_0` | 电池检测，本工程未用 |
| FMC | `HDF_PLATFORM_FMC_0` | 外部 SDRAM/SRAM/Flash，本工程未用 |

### 3.1 GPIO 逻辑索引 → 实际引脚（引脚表 Sheet「GPIO引脚分配」）

| HDF 索引 | 引脚 | 用途 | 有效电平 / 备注 |
|---:|---|---|---|
| 0 | PA0 | **KEY0**（WK_UP） | 低电平按下，HDF 内部上拉；本工程用于「长按 2s 恢复布防」 |
| 1 | PG6 | KEY2 | 低电平按下，未用 |
| 2 | PE2 | KEY1 | 低电平按下，未用 |
| 3 | PF9 | **LED0 暖白色**（Q5 三极管驱动） | 高电平点亮；本工程状态灯 |
| 4 | PF10 | **LED1 蓝色**（D7 系统灯） | 高电平点亮；本工程 UNLOCKED 指示 |
| 5 | PA8 | MOS1（驱动继电器/大电流负载） | 未用 |
| 6 | PB0 | OLED_SCLK（SPI 位翻转） | 推挽输出 |
| 7 | PB1 | OLED_RST | 厂商 oled.c 预留，当前未使用 |
| 8 | PB2 | OLED_D/C | 推挽输出 |
| 9 | PC13 | OLED_CS | 推挽输出 |
| 10 | PF11 | OLED_SDIN | 推挽输出 |
| 11 | PG15 | WIFI_RESET（ESP-12F RST） | 低电平复位 |
| 12 | PC7 | MOS2 | 未用 |
| 13 | PB0 | 与索引 6 重复（HCS 中两项指向同一引脚，以 OLED 用途为准） | — |
| 14–18 | — | 预留 / 未定义 | — |

> 注意：OLED 的 PB0/PB1/PB2/PC13/PF11 在 HDF 中同时被登记为普通 GPIO 与 SPI0 片内主机引脚；厂商 oled 驱动采用 GPIO 位翻转 4 线 SPI（不使用 HDF SPI 外设）。**PB0 与 PB1 在引脚表中分别被标为系统指示灯与 OLED 时钟，且 HCS 有重复登记**——本工程只使用厂商 `drivers/oled` 驱动，不直接操作这些引脚。

### 3.2 其它固定引脚（原理图）

| 功能 | 引脚 | 备注 |
|---|---|---|
| SHT31 ALERT | PC6 | 未使用（轮询方式） |
| 用户 ADC 输入 | PC0–PC5 | 未用 |
| 光耦隔离 5V/3.3V 输出 | PB5、PB13、PF0、PF1、PF2 | 未用 |
| 光耦隔离 24V 输入 | PA3、PA4、PA5、PA6、PA7、PC4、PC5 | 未用 |

## 4. I2C1 总线与挂载器件

- 总线：**I2C1**，`SCL = PB8 (AF4)`，`SDA = PB9 (AF4)`，4.7kΩ 上拉至 3.3V，HDF 配置 200kHz，`I2cOpen(1)`。
- 厂商驱动中 `I2C_DEVICE_NUM`、`SHT3X_I2C_BUS`、`NT3H_I2C_BUS`、LIS2DH12 驱动均使用 **port 1**（源码 `hdf_i2c`/各驱动头文件）。

| 器件 | 型号 | 7 位地址 | 依据 | 本工程使用 |
|---|---|---|---|---|
| 温湿度 | **SHT31-DIS**（Sensirion，±2%RH/±0.3℃） | **0x44**（ADDR 接地） | 厂商 `sht3x.h`：`DEFAULT_SHT3X_ADDR 0x44`；原理图第 4 页 U9 | 直接 HDF I2C，含 CRC8 |
| 三轴加速度 | **LIS2DH12**（ST，±2/4/8/16g，12bit） | **0x19**（`LIS2DH12_I2C_ADD_H=0x33 >> 1`，SA0 接高） | 厂商 `lis2dh12_reg.h` / `lis2dh12_api.c` | 直接 HDF I2C，±2g/50Hz HR |
| NFC 标签 | **NT3H1101 / NT3H1201**（NXP NTAG I2C plus，NFC Forum Type 2 Tag，被动双接口） | **0x55**（`NT3H1X_SLAVE_ADDRESS 0x55`，8 位写地址 0xAA/读 0xAB 的 7 位形式） | 厂商 `NT3H.h` / `NT3H.c`；原理图第 4 页（U10 处丝印分辨率不足，**具体尾缀 1101/1201 需按实物核对**，两者 I2C 协议一致） | 直接 HDF I2C 轮询 |
| 墨水屏/段码屏 | SLCD1.8（驱动 IC 地址 0x3D） | 0x3D | 厂商 `SLCD1.8` 驱动宏 | 未用（若实物焊有该屏，0x3D 与本工程器件无地址冲突） |

### 4.1 SHT31 要点
- 单次测量命令 `0x2400`（无时钟拉伸、高重复性），写 2 字节 → 等 20ms → 读 6 字节；
- 每 2 字节数据后跟 1 字节 CRC8：多项式 `0x31`、初值 `0xFF`、覆盖 2 字节；
- 换算（数据手册）：`T = -45 + 175 * rawT / 65535` ℃，`RH = 100 * rawRH / 65535` %；
- 厂商 `sht3x.c` 在换算后额外 `-2.0℃` 为课堂标定；本工程按数据手册不偏移（宏 `APP_SHT3X_CAL_OFFSET` 可配，默认 0，未加）。

### 4.2 LIS2DH12 要点
- `WHO_AM_I(0x0F)` 应为 `0x33`；`CTRL_REG1(0x20)=0x47`（ODR=50Hz，正常模式 HR，XYZ 使能）；`CTRL_REG4(0x23)=0x88`（BDU=1，FS=±2g，HR=1）；
- 输出 `OUT_X_L(0x28)` 起 6 字节小端、左对齐 12bit；读时寄存器地址或 `0x80` 自动递增；
- 换算与厂商 `lis2dh12_from_fs2_hr_to_mg()` 一致：`mg = (int16_lsb / 16) * 1.0`，`g = mg / 1000`。

### 4.3 NFC NT3H1X 要点（Type 2 Tag 被动双接口）
- 手机（RF 侧）把 `UNLOCK:2026` 写入 NDEF 文本记录；STM32 通过 I2C 轮询 EEPROM 用户区；
- I2C 协议（与厂商 `NT3H.c` 一致）：写 1 字节寄存器号（用户页从 `0x01` 起，页号=寄存器号），再连续读 16 字节 = 1 页；`0x77` 为最后页；
- **访问的是 EEPROM 用户区而非 0xF8 SRAM 直通区**（直通区仅在 RF 场存在时有效）；写页后需等待编程周期（厂商示例 300ms，本工程取 20ms 并仅在解锁清空时写）；
- 本工程读取前 4 页（64 字节），在原始字节流中直接匹配 ASCII `UNLOCK:2026`（兼容裸文本与 NDEF Text 包装）；命中后写入空 NDEF TLV（第 0 页 `03 00 FE ...`，其余页清零），防止重复解锁；
- 地址与型号已在 `app_config.h` 中宏化（`APP_NFC_I2C_ADDR 0x55` / `APP_NFC_UNLOCK_PASSWORD`），**如实物为 NT3H2111 等其他 Type 2 标签请先核对丝印与地址**。

## 5. 蜂鸣器（HDF PWM1 → TIM13_CH1 → PF8）

- 引脚表：`PF8` = TIM13_CH1，组号 5，引脚号 12；原理图 P6：PB8 经 R12(1k) 无源蜂鸣器到 VCC，需方波驱动；
- 厂商 `hdf_pwm` 初始化 TIM13：`Prescaler=84` → 计数时钟 1MHz；`PwmSetConfig(period, duty)` 以 **ns** 为单位；
- 周期 `250000ns` → **4kHz**（教程 P86：`1s/250000ns = 4kHz`），占空比 50% = `125000ns`，静音 = duty 0；
- API：`PwmOpen(1)` → `PwmSetConfig`（`PWM_NORMAL_POLARITY`、`PWM_ENABLE_STATUS`）→ `PwmSetDuty(handle, ns)` → `PwmClose`；
- 本工程：ALARM 常鸣（可被 `cmd_buzzer=0` 消音），UNLOCKED 进入时 100ms 响/100ms 停×2，`cmd_buzzer=1` 测试鸣叫 300ms。

## 6. OLED（1.3 寸 128×64，SSD1306 兼容，4 线 SPI 位翻转）

- 厂商 `drivers/oled`：`OledInit()`、`OledClear()`、`OledShowString(x, y, str)`；`y` 为页号（FONT 8×16 → 行号 `y = 0/2/4/6`，共 4 行 × 16 列 ASCII）；
- 底层命令：`0xB0+page`、`0x00/0x10` 列地址、`0x40` 起始行、`0x81/0xCF` 对比度、`0xA1`、`0xC8`、`0xA6`、`0xA8/0x3F`、`0xD3/0x00`、`0xD5/0x80`、`0xD9/0xF1`、`0xDA/0x12`、`0xDB/0x40`、`0x8D/0x14`、`0xA4`、`0xA6`；
- 引脚：CS=PC13，DC=PB2，SCLK=PB0，SDIN=PF11（HDF 索引 9/8/6/10），RST(PB1) 当前驱动未使用；
- 本工程不重写屏驱动，在 `sensor_drv.c` 仅做「定长 16 字符行缓冲 + 变化行局部刷新」适配。

## 7. Wi-Fi 与 MQTT（厂商联网样例）

- **ESP-12F（ESP8266）** 接 **USART3**：`PB10 = TX (AF7) → ESP_RXD`，`PB11 = RX (AF7) ← ESP_TXD`，复位 `PG15`；AT 固件由厂商 `drivers/wifi/esp_device.*` 驱动；
- 联网入口：`WifiStaConnect(ssid, pwd, timeout_ms)`（`wifi_sta_app.c`，返回 0 成功，内部按 10ms 轮询最长 `timeout_ms`；**厂商头文件 `wifi_sta_app.h` 中 `WifiStaDisconnect(voids)` 存在拼写错误，直接 include 会编译失败**，本工程只 `extern` 声明 `WifiStaConnect`）；
- 系统启动时 `S01_Net_service/wifi_sta_service.c` 已创建 `WIFI_STA_Thread` 并通过 `net_state_callBack` 管理 lwIP 网卡，应用层只需 `WifiStaConnect`；
- MQTT 客户端：厂商 `drivers/pahomqtt/mqtt_api.h`（paho embedded-c 封装 + lwIP socket）：
  - `MQTT_CLI_Handle *MqttApiInit(void)`；`int MqttApiConnect(handle, MQTT_CONNE_T *conn, timeout_ms)`；
  - `MQTT_SUB_T { sub_topic[64], qos, cb }` + `MqttApiSubscribe`；`MQTT_PUB_T { pub_topic[64], data[1024], len, qos, retained }` + `MqttApiPublish`；
  - `int MqttApiDisconnect(handle)`；`MqttApiDeinit(handle)`；返回码 `MQTT_STATUS_SUCCESS` 等见 `mqtt_api.h`；
  - **限制：发布/订阅主题缓冲区仅 64 字节**（含 NUL）。阿里云主题 `/sys/{pk}/{dn}/thing/...` 需满足 `39 + len(pk) + len(dn) <= 63`，`DeviceName` 建议 ≤ 12 字符；超长需把 `MQTT_PUB_TOPIC_SIZE`/`MQTT_SUB_TOPIC_SIZE` 改为 128 后重编（厂商源码，本工程不改，见 README）。
- 协议：阿里云 IoT MQTT-TCP 明文 1883（`securemode=3`），`clientId = {dn}|securemode=3,signmethod=hmacsha256,timestamp=2524608000000|`，`username = {dn}&{pk}`，`password = hex(HMAC-SHA256(ds, "clientId..deviceName..productKey..timestamp.."))`；
- 物模型字段与主题以 `docs/API_CONTRACT.md` 为准（以该文件为唯一契约）。

## 8. 资料中未能完全确认、需按实物核对的项

1. NFC 芯片具体尾缀（NT3H1101 还是 NT3H1201）——原理图第 4 页丝印分辨率不足，但 I2C 地址 0x55 与协议已由厂商驱动确认；代码宏 `APP_NFC_I2C_ADDR` 可改。
2. 板载 OLED 尺寸/驱动 IC 的丝印（原理图第 4 页 U8 标 «OLED 1.3»，驱动协议由厂商 `oled.c` 确认，为 SSD1306 兼容）。
3. 用户实际使用的 ST-LINK 虚拟串口号（任务指定 COM7；不同电脑可能不同）。
4. Wi-Fi SSID/密码与阿里云三元组属于部署参数，不在资料内，需现场配置（`app_config.h` / `device_triples.h`）。