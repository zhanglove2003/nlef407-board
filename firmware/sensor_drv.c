/*
 * sensor_drv.c — 板载外设驱动适配层实现
 *
 * 说明：
 *  1) I2C 统一使用 HDF I2cOpen(APP_I2C_BUS_NUM=1)，总线为 PB8(SCL)/PB9(SDA)，200kHz，
 *     与厂商 sht3x.c / lis2dh12_api.c / NT3H.c 完全一致（同为 I2C_DEVICE_NUM=1）。
 *  2) SHT31/LIS2DH12/NFC 直接基于 i2c_if.h 的 I2cTransfer 实现，寄存器时序依据芯片手册
 *     与厂商驱动（sht3x.c / lis2dh12_reg.h / NT3H.c）。
 *  3) OLED 底层（SSD1306 兼容 4 线 SPI 位翻转驱动）直接复用厂商 drivers/oled，不重复实现。
 */
#include "sensor_drv.h"

#include <stdio.h>
#include <string.h>

#include "app_config.h"
#include "cmsis_os2.h"
#include "gpio_if.h"
#include "hdf_log.h"
#include "i2c_if.h"
#include "oled.h"
#include "pwm_if.h"

#define LOG_TAG "[coldchain/drv]"

/* ========================================================================= */
/* 全局句柄                                                                  */
/* ========================================================================= */
static DevHandle g_i2c = NULL;
static DevHandle g_pwm = NULL;
static int g_buzzer_on = 0;
static int g_sht_ok = 0;
static uint8_t g_sht_addr = APP_SHT3X_ADDR;
static uint32_t g_sht_retry_cnt = 0;
static int g_lis_ok = 0;
static int g_nfc_ok = 0;

/* ========================================================================= */
/* I2C 基础收发                                                              */
/* ========================================================================= */
static int i2c_write(uint8_t addr, const uint8_t *data, uint32_t len)
{
    struct I2cMsg msg;
    memset(&msg, 0, sizeof(msg));
    msg.addr = addr;
    msg.buf = (uint8_t *)data;
    msg.len = len;
    msg.flags = 0;
    if (I2cTransfer(g_i2c, &msg, 1) != 1) {
        return -1;
    }
    return 0;
}

static int i2c_read(uint8_t addr, uint8_t *data, uint32_t len)
{
    struct I2cMsg msg;
    memset(&msg, 0, sizeof(msg));
    msg.addr = addr;
    msg.buf = data;
    msg.len = len;
    msg.flags = I2C_FLAG_READ;
    if (I2cTransfer(g_i2c, &msg, 1) != 1) {
        return -1;
    }
    return 0;
}

/* 先写寄存器地址再连续读（复合消息，无 STOP 间隔） */
static int i2c_write_read(uint8_t addr, const uint8_t *wbuf, uint32_t wlen,
                          uint8_t *rbuf, uint32_t rlen)
{
    struct I2cMsg msg[2];
    memset(msg, 0, sizeof(msg));
    msg[0].addr = addr;
    msg[0].buf = (uint8_t *)wbuf;
    msg[0].len = wlen;
    msg[0].flags = 0;
    msg[1].addr = addr;
    msg[1].buf = rbuf;
    msg[1].len = rlen;
    msg[1].flags = I2C_FLAG_READ;
    if (I2cTransfer(g_i2c, msg, 2) != 2) {
        return -1;
    }
    return 0;
}

/* ========================================================================= */
/* SHT31 温湿度                                                              */
/* ========================================================================= */
/* SHT3x CRC8：多项式 0x31 (x^8+x^5+x^4+1)，初值 0xFF，覆盖 2 字节数据 */
static uint8_t sht31_crc8(const uint8_t *data, uint8_t len)
{
    uint8_t crc = 0xFF;
    uint8_t i, bit;

    for (i = 0; i < len; i++) {
        crc ^= data[i];
        for (bit = 8; bit > 0; bit--) {
            if (crc & 0x80) {
                crc = (uint8_t)((crc << 1) ^ 0x31);
            } else {
                crc = (uint8_t)(crc << 1);
            }
        }
    }
    return crc;
}

static int sht31_init_quiet(int verbose)
{
    uint8_t cmd[2] = {APP_SHT3X_CMD_SOFT_RESET_MSB, APP_SHT3X_CMD_SOFT_RESET_LSB};

    g_sht_addr = APP_SHT3X_ADDR;
    if (i2c_write(APP_SHT3X_ADDR, cmd, 2) != 0) {
        if (verbose) {
            printf("%s I2C1 probe SHT31 0x%02X: no ACK\r\n", LOG_TAG, APP_SHT3X_ADDR);
        }
        if (i2c_write(0x45, cmd, 2) == 0) {
            g_sht_addr = 0x45;
            printf("%s I2C1 probe SHT31 0x45: ACK (using alt addr 0x45)\r\n", LOG_TAG);
            osDelay(APP_SHT3X_RESET_WAIT_MS);
            return 0;
        }
        if (verbose) {
            printf("%s I2C1 probe SHT31 0x45: no ACK\r\n", LOG_TAG);
        }
        return -1;
    }
    printf("%s I2C1 probe SHT31 0x%02X: ACK\r\n", LOG_TAG, APP_SHT3X_ADDR);
    osDelay(APP_SHT3X_RESET_WAIT_MS);
    return 0;
}

static int sht31_init(void)
{
    return sht31_init_quiet(1);
}

int sht3x_read(double *temp_c, double *humi_rh)
{
    uint8_t cmd[2] = {APP_SHT3X_CMD_MEAS_MSB, APP_SHT3X_CMD_MEAS_LSB};
    uint8_t buf[6] = {0};
    uint16_t raw_t, raw_h;

    if (g_i2c == NULL || temp_c == NULL || humi_rh == NULL) {
        return -1;
    }
    if (!g_sht_ok) {
        /* 未检测到 SHT31 时降频为每 30s（60*500ms）静默重试一次，避免 500ms 超时占满 CPU */
        g_sht_retry_cnt++;
        if (g_sht_retry_cnt < 60u) {
            return -2;
        }
        g_sht_retry_cnt = 0;
        if (sht31_init_quiet(0) != 0) {
            return -2;
        }
        g_sht_ok = 1;
    }
    /* 单次测量（无时钟拉伸）：发命令 → 等待转换 → 读 6 字节 */
    if (i2c_write(g_sht_addr, cmd, 2) != 0) {
        HDF_LOGE("%s SHT31 write meas cmd failed", LOG_TAG);
        return -3;
    }
    osDelay(APP_SHT3X_MEAS_WAIT_MS);
    if (i2c_read(g_sht_addr, buf, 6) != 0) {
        HDF_LOGE("%s SHT31 read data failed", LOG_TAG);
        return -3;
    }

    /* 温度：buf[0..1] + CRC(buf[0..1])；湿度：buf[3..4] + CRC(buf[3..4]) */
    if (sht31_crc8(&buf[0], 2) != buf[2]) {
        HDF_LOGE("%s SHT31 temp CRC mismatch: calc 0x%02X recv 0x%02X", LOG_TAG, sht31_crc8(&buf[0], 2), buf[2]);
        return -4;
    }
    if (sht31_crc8(&buf[3], 2) != buf[5]) {
        HDF_LOGE("%s SHT31 humi CRC mismatch: calc 0x%02X recv 0x%02X", LOG_TAG, sht31_crc8(&buf[3], 2), buf[5]);
        return -4;
    }

    raw_t = (uint16_t)(((uint16_t)buf[0] << 8) | buf[1]);
    raw_h = (uint16_t)(((uint16_t)buf[3] << 8) | buf[4]);

    /* 数据手册换算公式（厂商 sht3x.c 相同；厂商样例额外 -2℃ 为课堂标定，此处按手册默认偏移 0） */
    *temp_c = -45.0 + 175.0 * (double)raw_t / 65535.0 + APP_SHT3X_CAL_OFFSET;
    *humi_rh = 100.0 * (double)raw_h / 65535.0;
    return 0;
}

/* ========================================================================= */
/* LIS2DH12 三轴加速度                                                       */
/* ========================================================================= */
#define LIS2DH12_REG_WHO_AM_I   0x0F
#define LIS2DH12_REG_CTRL_REG1  0x20
#define LIS2DH12_REG_CTRL_REG4  0x23
#define LIS2DH12_REG_OUT_X_L    0x28
#define LIS2DH12_AUTO_INC       0x80

static int lis2dh12_write_reg(uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = {reg, val};
    return i2c_write(APP_LIS2DH12_ADDR, buf, 2);
}

static int lis2dh12_read_regs(uint8_t reg, uint8_t *buf, uint8_t len)
{
    uint8_t addr = (uint8_t)(reg | LIS2DH12_AUTO_INC);
    return i2c_write_read(APP_LIS2DH12_ADDR, &addr, 1, buf, len);
}

static int lis2dh12_init(void)
{
    uint8_t who = 0;

    if (lis2dh12_read_regs(LIS2DH12_REG_WHO_AM_I, &who, 1) != 0) {
        uint8_t alt_reg = (uint8_t)(LIS2DH12_REG_WHO_AM_I | LIS2DH12_AUTO_INC);
        uint8_t alt_who = 0;
        printf("%s I2C1 probe LIS2DH12 0x%02X: no ACK\r\n", LOG_TAG, APP_LIS2DH12_ADDR);
        if (i2c_write_read(0x18, &alt_reg, 1, &alt_who, 1) == 0) {
            printf("%s I2C1 probe LIS2DH12 0x18: ACK WHO_AM_I=0x%02X\r\n", LOG_TAG, alt_who);
        } else {
            printf("%s I2C1 probe LIS2DH12 0x18: no ACK\r\n", LOG_TAG);
        }
        return -1;
    }
    printf("%s I2C1 probe LIS2DH12 0x%02X: ACK WHO_AM_I=0x%02X\r\n", LOG_TAG, APP_LIS2DH12_ADDR, who);
    if (who != APP_LIS2DH12_WHO_AM_I) {
        printf("%s LIS2DH12 WHO_AM_I mismatch (expect 0x%02X)\r\n", LOG_TAG, APP_LIS2DH12_WHO_AM_I);
        return -1;
    }
    /* CTRL_REG1=0x47: ODR=50Hz, 正常模式(HR), XYZ 三轴使能
     * CTRL_REG4=0x88: BDU=1（高低字节同步更新，防止读撕裂）, FS=±2g, HR=1（12bit） */
    if (lis2dh12_write_reg(LIS2DH12_REG_CTRL_REG1, APP_LIS2DH12_CTRL_REG1) != 0 ||
        lis2dh12_write_reg(LIS2DH12_REG_CTRL_REG4, APP_LIS2DH12_CTRL_REG4) != 0) {
        printf("%s LIS2DH12 config failed\r\n", LOG_TAG);
        return -1;
    }
    osDelay(10);
    return 0;
}

/* ±2g 高分辨率 12bit：数据在 16 位寄存器中左对齐，1 LSB = 1mg/16，
 * 与厂商 lis2dh12_from_fs2_hr_to_mg(): (lsb/16)*1.0 mg 完全一致 */
static double lis2dh12_lsb_to_g(int16_t lsb)
{
    return ((double)lsb / 16.0) / 1000.0;
}

int lis2dh12_read_g(double *ax, double *ay, double *az)
{
    uint8_t raw[6] = {0};
    int16_t rx, ry, rz;

    if (g_i2c == NULL || ax == NULL || ay == NULL || az == NULL) {
        return -1;
    }
    if (!g_lis_ok) {
        return -2;
    }
    if (lis2dh12_read_regs(LIS2DH12_REG_OUT_X_L, raw, 6) != 0) {
        HDF_LOGE("%s LIS2DH12 read XYZ failed", LOG_TAG);
        return -3;
    }
    /* 小端：OUT_X_L, OUT_X_H, OUT_Y_L, OUT_Y_H, OUT_Z_L, OUT_Z_H */
    rx = (int16_t)(((uint16_t)raw[1] << 8) | raw[0]);
    ry = (int16_t)(((uint16_t)raw[3] << 8) | raw[2]);
    rz = (int16_t)(((uint16_t)raw[5] << 8) | raw[4]);

    *ax = lis2dh12_lsb_to_g(rx);
    *ay = lis2dh12_lsb_to_g(ry);
    *az = lis2dh12_lsb_to_g(rz);
    return 0;
}

/* ========================================================================= */
/* NFC NT3H1X（NTAG I2C plus，Type 2 Tag 被动双接口）                          */
/* ========================================================================= */
/* 与厂商 NT3H.c 相同的访问协议：写 1 字节寄存器地址（用户页从 0x01 开始），
 * 再连续读 16 字节（一页）。注意 NT3H 的 SRAM 直通区(0xF8)仅在 RF 场存在时有效，
 * 这里访问的是 EEPROM 用户区，手机贴近时写入、STM32 通过 I2C 轮询读取。 */
int nfc_read_user(uint8_t *buf, size_t len)
{
    size_t pages, p;
    uint8_t reg;

    if (g_i2c == NULL || buf == NULL || len == 0) {
        return -1;
    }
    pages = (len + APP_NFC_PAGE_SIZE - 1) / APP_NFC_PAGE_SIZE;
    if (pages > APP_NFC_READ_PAGES) {
        pages = APP_NFC_READ_PAGES;
    }
    for (p = 0; p < pages; p++) {
        reg = (uint8_t)(APP_NFC_USER_START_REG + p);
        if (i2c_write_read(APP_NFC_I2C_ADDR, &reg, 1, buf + p * APP_NFC_PAGE_SIZE, APP_NFC_PAGE_SIZE) != 0) {
            return -2;
        }
    }
    return 0;
}

/* 写一页（16 字节）：[reg, data0..15] */
static int nfc_write_page(uint8_t page, const uint8_t *page_data)
{
    uint8_t buf[APP_NFC_PAGE_SIZE + 1];
    buf[0] = (uint8_t)(APP_NFC_USER_START_REG + page);
    memcpy(&buf[1], page_data, APP_NFC_PAGE_SIZE);
    if (i2c_write(APP_NFC_I2C_ADDR, buf, sizeof(buf)) != 0) {
        return -1;
    }
    osDelay(APP_NFC_WRITE_WAIT_MS); /* 等待 EEPROM 编程周期 */
    return 0;
}

int nfc_clear_user(void)
{
    uint8_t empty[APP_NFC_PAGE_SIZE];
    int p;

    if (g_i2c == NULL) {
        return -1;
    }
    memset(empty, 0, sizeof(empty));
    /* 第 0 页写入空 NDEF TLV：T=0x03, L=0x00, 终结符=0xFE */
    empty[0] = 0x03;
    empty[1] = 0x00;
    empty[2] = 0xFE;
    if (nfc_write_page(0, empty) != 0) {
        HDF_LOGE("%s NFC clear page0 failed", LOG_TAG);
        return -1;
    }
    /* 剩余页清零，避免旧口令残留在后续页 */
    memset(empty, 0, sizeof(empty));
    for (p = 1; p < APP_NFC_READ_PAGES; p++) {
        if (nfc_write_page((uint8_t)p, empty) != 0) {
            HDF_LOGE("%s NFC clear page%d failed", LOG_TAG, p);
            return -1;
        }
    }
    return 0;
}

static int buffer_contains(const uint8_t *buf, size_t len, const char *needle)
{
    size_t nlen = strlen(needle);
    size_t i;

    if (nlen == 0 || len < nlen) {
        return 0;
    }
    for (i = 0; i + nlen <= len; i++) {
        if (memcmp(&buf[i], needle, nlen) == 0) {
            return 1;
        }
    }
    return 0;
}

int nfc_poll_unlock(void)
{
    uint8_t buf[APP_NFC_READ_PAGES * APP_NFC_PAGE_SIZE];

    if (g_i2c == NULL || !g_nfc_ok) {
        return -1;
    }
    memset(buf, 0, sizeof(buf));
    if (nfc_read_user(buf, sizeof(buf)) != 0) {
        return -1;
    }
    /* 直接在原始用户区字节流里匹配 ASCII 口令：无论手机写入的是裸文本还是 NDEF Text 记录都能命中 */
    if (buffer_contains(buf, sizeof(buf), APP_NFC_UNLOCK_PASSWORD)) {
        HDF_LOGI("%s NFC unlock password matched, clearing tag", LOG_TAG);
        if (nfc_clear_user() != 0) {
            HDF_LOGE("%s NFC clear after unlock failed", LOG_TAG);
        }
        return 1;
    }
    return 0;
}

/* ========================================================================= */
/* 蜂鸣器：HDF PWM1 → TIM13_CH1 → PF8，4kHz                                     */
/* ========================================================================= */
int buzzer_init(void)
{
    struct PwmConfig cfg;

    g_pwm = PwmOpen(APP_PWM_NUM);
    if (g_pwm == NULL) {
        HDF_LOGE("%s PwmOpen(%d) failed", LOG_TAG, APP_PWM_NUM);
        return -1;
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.period = APP_PWM_PERIOD_NS;     /* 250000ns → 4kHz */
    cfg.duty = APP_PWM_SILENT_DUTY_NS;  /* 初始静音 */
    cfg.number = 0;                     /* 无限个方波 */
    cfg.polarity = PWM_NORMAL_POLARITY;
    cfg.status = PWM_ENABLE_STATUS;
    if (PwmSetConfig(g_pwm, &cfg) != 0) {
        printf("%s PwmSetConfig(PWM%d) failed\r\n", LOG_TAG, APP_PWM_NUM);
        PwmClose(g_pwm);
        g_pwm = NULL;
        return -1;
    }
    /* cfg.duty 已为 APP_PWM_SILENT_DUTY_NS，避免冗余调用触发 pwm_core E 级警告 */
    g_buzzer_on = 0;
    return 0;
}

int buzzer_set(int on)
{
    int want = on ? 1 : 0;
    int32_t ret;

    if (g_pwm == NULL) {
        return -1;
    }
    if (want == g_buzzer_on) {
        return 0; /* 缓存状态未变化，跳过重复下发以消除 pwm_core 冗余配置告警 */
    }
    ret = PwmSetDuty(g_pwm, want ? APP_PWM_BEEP_DUTY_NS : APP_PWM_SILENT_DUTY_NS);
    if (ret != 0) {
        HDF_LOGE("%s PwmSetDuty failed ret=%ld", LOG_TAG, (long)ret);
        return -1;
    }
    g_buzzer_on = want;
    return 0;
}

int buzzer_get(void)
{
    return g_buzzer_on;
}

/* ========================================================================= */
/* LED / 按键                                                                */
/* ========================================================================= */
int led_init(void)
{
    /* gpio 方向/上下拉已在 hdf.hcs gpio_config 中配置为推挽输出。
     * 仅控制暖白 LED (PF9, HDF pin=89)；蓝灯 LED1 (PF10, HDF pin=90) 交由系统 S04_sys_sta_service 心跳维护，避免争用。 */
    led_warm_set(0);
    return 0;
}

void led_warm_set(int on)
{
    (void)GpioWrite(APP_GPIO_LED_WARM,
                    on ? APP_GPIO_LED_WARM_ACTIVE_LEVEL : !APP_GPIO_LED_WARM_ACTIVE_LEVEL);
}

void led_blue_set(int on)
{
    (void)GpioWrite(APP_GPIO_LED_BLUE,
                    on ? APP_GPIO_LED_BLUE_ACTIVE_LEVEL : !APP_GPIO_LED_BLUE_ACTIVE_LEVEL);
}

int key0_is_pressed(void)
{
    uint16_t val = 1;

    if (GpioRead(APP_GPIO_KEY0, &val) != 0) {
        return 0;
    }
    return (val == APP_KEY0_PRESSED_LEVEL) ? 1 : 0;
}

/* ========================================================================= */
/* OLED 适配层（复用厂商 drivers/oled）                                       */
/* ========================================================================= */
/* 厂商驱动：128x64，页寻址，FONT_SIZE=16（8x16）→ 每页 2 行像素，共 4 行文本，
 * y 参数以页为单位取 0/2/4/6。这里把每行格式化为 16 字符定长串覆盖写入，
 * 不整屏清屏，避免闪烁。 */
int oled_init(void)
{
    OledInit();
    OledClear();
    return 0;
}

int oled_show_line(int line, const char *text)
{
    char buf[APP_OLED_COLS + 1];
    int i;

    if (line < 0 || line >= APP_OLED_LINES || text == NULL) {
        return -1;
    }
    /* 截断/补空格到 16 列 */
    for (i = 0; i < APP_OLED_COLS; i++) {
        char c = text[i];
        buf[i] = (c == '\0') ? ' ' : c;
        if (c == '\0') {
            i++;
            break;
        }
    }
    for (; i < APP_OLED_COLS; i++) {
        buf[i] = ' ';
    }
    buf[APP_OLED_COLS] = '\0';
    OledShowString(0, (uint8_t)(line * 2), buf);
    return 0;
}

/* ========================================================================= */
/* 统一初始化/去初始化                                                        */
/* ========================================================================= */
int sensor_drv_init(void)
{
    g_i2c = I2cOpen(APP_I2C_BUS_NUM);
    if (g_i2c == NULL) {
        HDF_LOGE("%s I2cOpen(%d) failed", LOG_TAG, APP_I2C_BUS_NUM);
        return -1;
    }

    g_sht_retry_cnt = 0;
    g_sht_ok = (sht31_init() == 0) ? 1 : 0;
    g_lis_ok = (lis2dh12_init() == 0) ? 1 : 0;
    /* NFC 无法主动探测芯片 ID（读制造数据需额外时序），通过一次用户区读取判断是否在线 */
    {
        uint8_t tmp[APP_NFC_PAGE_SIZE];
        g_nfc_ok = (nfc_read_user(tmp, sizeof(tmp)) == 0) ? 1 : 0;
        if (g_nfc_ok) {
            printf("%s I2C1 probe NFC(NT3H) 0x%02X: ACK\r\n", LOG_TAG, APP_NFC_I2C_ADDR);
        } else {
            printf("%s I2C1 probe NFC(NT3H) 0x%02X: no ACK, unlock by NFC disabled\r\n", LOG_TAG, APP_NFC_I2C_ADDR);
        }
    }
    /* 额外单次汇总已响应候选地址（避免对 0x08..0x77 全扫触发 112 次 HAL 超时刷屏） */
    {
        uint8_t dummy = 0;
        int slcd_ok = (i2c_read(0x3D, &dummy, 1) == 0) ? 1 : 0;
        printf("%s I2C1 scan found:%s%s%s%s%s\r\n", LOG_TAG,
               g_sht_ok ? ((g_sht_addr == 0x45) ? " 0x45" : " 0x44") : "",
               g_lis_ok ? " 0x19" : "",
               slcd_ok ? " 0x3D" : "",
               g_nfc_ok ? " 0x55" : "",
               (!g_sht_ok && !g_lis_ok && !slcd_ok && !g_nfc_ok) ? " (none)" : "");
    }

    if (buzzer_init() != 0) {
        printf("%s buzzer(PWM%d) init failed\r\n", LOG_TAG, APP_PWM_NUM);
    }
    led_init();
    oled_init();

    printf("%s init done: sht31=%d lis2dh12=%d nfc=%d pwm=%d\r\n", LOG_TAG,
           g_sht_ok, g_lis_ok, g_nfc_ok, (g_pwm != NULL) ? 1 : 0);
    return 0;
}

void sensor_drv_deinit(void)
{
    if (g_pwm != NULL) {
        if (g_buzzer_on != 0) {
            (void)PwmSetDuty(g_pwm, APP_PWM_SILENT_DUTY_NS);
        }
        PwmClose(g_pwm);
        g_pwm = NULL;
    }
    if (g_i2c != NULL) {
        I2cClose(g_i2c);
        g_i2c = NULL;
    }
    g_sht_ok = 0;
    g_lis_ok = 0;
    g_nfc_ok = 0;
    g_buzzer_on = 0;
}