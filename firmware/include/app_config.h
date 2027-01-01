/*
 * app_config.h — 智能冷链/精密物品运输监测仪 固件集中配置
 *
 * 目标硬件：新大陆 NLE-liteos 鸿蒙 M4 轻设备开发板（NOH-MI / nlef407）
 *   MCU: STM32F407ZGT6 (Cortex-M4 168MHz) + OpenHarmony LiteOS-M
 *   硬件依据：docs/HARDWARE_CONSTRAINTS.md（引脚/总线/芯片型号均来自厂商资料）
 *
 * 所有可调宏集中在本文件；修改硬件接线或阈值时只改这里。
 */
#ifndef APP_CONFIG_H
#define APP_CONFIG_H

/* ========================================================================= */
/* 1. 阿里云 IoT 平台（MQTT/TCP 直连）                                        */
/* ========================================================================= */
/* 三元组（PRODUCT_KEY / DEVICE_NAME / DEVICE_SECRET）不写在本文件，
 * 由 tools/gen_device_config.py 从 cloud/aliyun_env.json 生成 firmware/device_triples.h；
 * 未生成时 iot_mqtt.c 自动回退到 firmware/device_triples.example.h 的占位值。 */
#define APP_ALIYUN_PORT                 1883      /* TCP 直连端口（TLS 为 8883） */
#define APP_ALIYUN_MQTT_VERSION         "1.0"     /* Alink 协议版本 */
#define APP_MQTT_KEEPALIVE_S            60
#define APP_MQTT_CONNECT_TIMEOUT_MS     3000
#define APP_MQTT_RECONNECT_INTERVAL_MS  5000      /* 断线重连间隔 */
#define APP_MQTT_TASK_TICK_MS           100       /* 上报任务轮询节拍 */
#define APP_MQTT_PUB_TASK_STACK         4096
#ifndef APP_CMD_QUEUE_DEPTH
#define APP_CMD_QUEUE_DEPTH            4
#endif
#ifndef APP_ACK_QUEUE_DEPTH
#define APP_ACK_QUEUE_DEPTH            8
#endif

/* ========================================================================= */
/* 2. Wi-Fi（板载 ESP-12F，USART3: PB10=TX→ESP_RXD, PB11=RX←ESP_TXD）          */
/*    保留旧 Wi-Fi 占位宏；运行时使用配网服务管理的配置。                      */
/* ========================================================================= */
#ifndef APP_WIFI_SSID
#define APP_WIFI_SSID                   "YOUR_WIFI_SSID"
#endif
#ifndef APP_WIFI_PASSWORD
#define APP_WIFI_PASSWORD               "YOUR_WIFI_PASSWORD"
#endif
#define APP_WIFI_CONNECT_TIMEOUT_MS     15000

/* 演示默认值；生产环境通过私有构建配置提供可信地址、令牌与热点口令。 */
#ifndef CONSOLE_BASE_URL
#define CONSOLE_BASE_URL               "http://192.168.1.100:8000"
#endif
#ifndef CONSOLE_TOKEN
#define CONSOLE_TOKEN                  ""
#endif
#ifndef PROV_AP_SSID
#define PROV_AP_SSID                   "NLEF407-Setup"
#endif
#ifndef PROV_AP_PASSWORD
#define PROV_AP_PASSWORD               ""
#endif
#ifndef PROV_PORTAL_IDLE_MS
#define PROV_PORTAL_IDLE_MS            600000u
#endif
#ifndef PROV_TRIAL_TIMEOUT_MS
#define PROV_TRIAL_TIMEOUT_MS          15000u
#endif

/* ========================================================================= */
/* 3. 任务周期与交互时序                                                      */
/* ========================================================================= */
#define APP_TICK_MS                     50        /* 监测任务基础节拍 */
#define APP_SAMPLE_DIV                  (500 / APP_TICK_MS)   /* 500ms 采样一次 */
#define APP_REPORT_PERIOD_MS            2000      /* 周期上报 2s，状态变化立即上报 */
#define APP_KEY_LONG_PRESS_MS           2000      /* KEY0 长按恢复布防 */
#define APP_ALARM_BLINK_MS              500       /* ALARM 状态 500ms 闪灯 */
#define APP_UNLOCK_BEEP_ON_MS           100       /* 解锁短鸣：响 100ms */
#define APP_UNLOCK_BEEP_OFF_MS          100       /* 解锁短鸣：停 100ms */
#define APP_UNLOCK_BEEP_COUNT           2         /* 解锁短鸣：两声 */
#define APP_TEST_BEEP_MS                300       /* cmd_buzzer=1 测试鸣叫时长 */
#define APP_VOICE_SPK_VOL               80        /* WM8978 扬声器音量 0..100（内部映射 0..60，80≈48/63） */

/* 音乐流参数独立于 16 kHz 语音提示。 */
#ifndef AUDIO_STREAM_RING_BYTES
#define AUDIO_STREAM_RING_BYTES        16384u
#endif
#ifndef AUDIO_STREAM_PREFILL_MS
#define AUDIO_STREAM_PREFILL_MS        2000u
#endif
#ifndef AUDIO_STREAM_SAMPLE_RATE
#define AUDIO_STREAM_SAMPLE_RATE       8000u
#endif
#ifndef AUDIO_STREAM_BLOCK_SAMPLES
#define AUDIO_STREAM_BLOCK_SAMPLES     256u
#endif
#ifndef AUDIO_DEFAULT_VOLUME
#define AUDIO_DEFAULT_VOLUME           60
#endif

/* ========================================================================= */
/* 4. 监测算法与默认阈值（与 docs/API_CONTRACT.md 严格一致）                   */
/* ========================================================================= */
#define APP_FILTER_N                    5         /* 滑动平均窗口 N=5 */
#define APP_TEMP_MIN_DEFAULT            2.0       /* ℃ 冷链下限 */
#define APP_TEMP_MAX_DEFAULT            30.0      /* ℃ 冷链上限 */
#define APP_TILT_MAX_DEFAULT            35.0      /* ° 倾倒阈值 */
#define APP_TILT_CONFIRM_COUNT          3         /* 连续 3 次越界确认倾倒 */
#define APP_IMPACT_HIGH_G               2.2       /* 撞击：合加速度 > 2.2g */
#define APP_IMPACT_LOW_G                0.3       /* 撞击：合加速度 < 0.3g（失重/脱落） */
/* 湿度告警默认不启用（下限 0、上限 100 不会越界），仅保留 alarm_type=2 通道 */
#define APP_HUMI_MIN_DEFAULT            0.0
#define APP_HUMI_MAX_DEFAULT            100.0

/* 阈值合法性范围（云端下发校验用） */
#define APP_TEMP_LIMIT_MIN              (-40.0)
#define APP_TEMP_LIMIT_MAX              (125.0)
#define APP_TILT_LIMIT_MIN              (5.0)
#define APP_TILT_LIMIT_MAX              (90.0)

/* ========================================================================= */
/* 5. 板级硬件资源（全部来自厂商引脚分配表 / hdf.hcs / 原理图）               */
/* ========================================================================= */
/* --- I2C1：PB8=SCL, PB9=SDA，200kHz，上拉 4.7k，共享总线 --- */
#define APP_I2C_BUS_NUM                 1         /* hdf.hcs: i2c1_config port=1 → I2cOpen(1) */
#define APP_SHT3X_ADDR                  0x44      /* SHT31-DIS，ADDR 接地；厂商 sht3x.h DEFAULT_SHT3X_ADDR=0x44 */
#define APP_SHT3X_CMD_MEAS_MSB          0x24      /* 单次测量，无时钟拉伸，高重复性 0x2400 */
#define APP_SHT3X_CMD_MEAS_LSB          0x00
#define APP_SHT3X_MEAS_WAIT_MS          20        /* 高重复性最大转换时间 15ms，留余量 20ms */
#define APP_SHT3X_CMD_SOFT_RESET_MSB    0x30
#define APP_SHT3X_CMD_SOFT_RESET_LSB    0xA2
#define APP_SHT3X_RESET_WAIT_MS         20
#define APP_SHT3X_CAL_OFFSET            0.0       /* 温度标定偏移(℃)：厂商样例为 -2.0，本工程按数据手册取 0.0 */

#define APP_LIS2DH12_ADDR               0x19      /* 7 位地址：LIS2DH12_I2C_ADD_H(0x33)>>1，SDO/SA0 接低时为 0x18 */
#define APP_LIS2DH12_WHO_AM_I           0x33      /* WHO_AM_I 寄存器(0x0F) 期望返回值 */
#define APP_LIS2DH12_CTRL_REG1          0x47      /* ODR=50Hz, LPen=0(HR), Z/Y/X 使能 */
#define APP_LIS2DH12_CTRL_REG4          0x88      /* BDU=1, FS=±2g, HR=1(12bit) */

/* --- NFC：NT3H1101/NT3H1201（NTAG I2C plus，NFC Forum Type 2 Tag，被动双接口） --- */
#define APP_NFC_I2C_ADDR                0x55      /* 厂商 NT3H.h: NT3H1X_SLAVE_ADDRESS 0x55 */
#define APP_NFC_USER_START_REG          0x01      /* 用户区起始页（页 0 = reg 0x01） */
#define APP_NFC_PAGE_SIZE               16        /* 每页 16 字节 */
#define APP_NFC_READ_PAGES              4         /* 读取用户区前 4 页 = 64 字节，足够覆盖口令记录 */
#define APP_NFC_WRITE_WAIT_MS           20        /* 写页后等待 EEPROM 编程完成 */
#define APP_NFC_UNLOCK_PASSWORD         "UNLOCK:2026"  /* NFC 解锁口令（ASCII，见契约） */

/* --- 蜂鸣器：PF8 = TIM13_CH1，HDF PWM1，4kHz（周期 250000ns） --- */
#define APP_PWM_NUM                     1         /* hdf.hcs: pwm1_config → serviceName HDF_PLATFORM_PWM_1 → PwmOpen(1) */
#define APP_PWM_PERIOD_NS               250000    /* 250us → 4kHz */
#define APP_PWM_BEEP_DUTY_NS            125000    /* 50% 占空比，声音最大 */
#define APP_PWM_SILENT_DUTY_NS          0

/* --- 暖白 LED：PF9（group=5, pin=9 → gpio_driver.c 编码 5*16+9=89） --- */
#define APP_GPIO_LED_WARM               89        /* 真实 HDF gpio 号 PF9 */
#define APP_GPIO_LED_WARM_ACTIVE_LEVEL  1         /* Q5 三极管高电平点亮 */
/* --- 蓝色 LED（系统状态灯 D7）：PF10（group=5, pin=10 → 5*16+10=90） --- */
#define APP_GPIO_LED_BLUE               90        /* 与 S04_sys_sta_service SYS_STA_LED_NUM=90 一致 */
#define APP_GPIO_LED_BLUE_ACTIVE_LEVEL  0         /* 厂商 sys_sta_service.c:10 注释为低电平点亮 */
/* --- KEY0：PA0（group=0, pin=0 → 0），板卡实测空闲为低电平、按下为高电平 --- */
#define APP_GPIO_KEY0                   0         /* 真实 HDF gpio 号 PA0 */
#define APP_KEY0_PRESSED_LEVEL          1         /* #53 实测：设为 0 时上电 2s 误触发长按，改为高电平有效 */
/* KEY1：PE2 (4*16+2)，按原理图外部上拉、按下低；丝印及极性待实板确认。 */
#ifndef APP_GPIO_KEY1
#define APP_GPIO_KEY1                  66
#endif
#ifndef APP_KEY1_PRESSED_LEVEL
#define APP_KEY1_PRESSED_LEVEL         0
#endif
#ifndef APP_KEY1_LONG_PRESS_MS
#define APP_KEY1_LONG_PRESS_MS         3000u
#endif
/* 风扇：PA8 MOS，负载和感性保护核实前禁用，禁用时不写此引脚。 */
#ifndef APP_FAN_ENABLE
#define APP_FAN_ENABLE                 0
#endif
#ifndef APP_GPIO_FAN
#define APP_GPIO_FAN                   8
#endif
#ifndef APP_GPIO_FAN_ACTIVE_LEVEL
#define APP_GPIO_FAN_ACTIVE_LEVEL      1
#endif
/* --- 其它（勿动）：PB0/PB1/PB2/PC13/PF11=OLED、PG15=WIFI_RESET --- */

/* --- OLED：1.3 寸 128x64，SSD1306 兼容，4 线 SPI（厂商 oled 驱动） --- */
#define APP_OLED_LINES                  4         /* 8x16 字体：4 行 */
#define APP_OLED_COLS                   16        /* 128px / 8px = 16 列 */

/* ========================================================================= */
/* 6. 脚本/自检宏（默认关闭）                                                 */
/* ========================================================================= */
/* 定义 APP_FORCE_ALARM_TEST=1 可在 shell 用 e coldchain 时注入温度越界样本做联调（仅调试用） */

#endif /* APP_CONFIG_H */
