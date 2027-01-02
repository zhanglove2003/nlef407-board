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
#include "display.h"
#include "gpio_if.h"
#include "hdf_log.h"
#include "i2c_if.h"
#include "nfc_ndef.h"
#include "oled.h"
#include "pwm_if.h"

#define SENSOR_TAG "[coldchain/drv]"

#if APP_NFC_READ_PAGES * APP_NFC_PAGE_SIZE != NFC_USER_BYTES
#error "NFC user area must match the NDEF window"
#endif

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

/* 门户线程可写导航：互斥范围为一次完整测量或 NFC 读改验，而不是单次传输。
 * 互斥量跨 shell 重启保留，停机后晚到的请求只能看到已关闭的总线。 */
static osMutexId_t g_bus_mutex;

static int bus_lock(void)
{
    return g_bus_mutex != NULL && osMutexAcquire(g_bus_mutex, osWaitForever) == osOK ? 0 : -1;
}

/* 禁止在监测节拍中排队等待 worker 的 EEPROM 编程。忙时弃本次采样。 */
static int bus_try_lock(void)
{
    if (g_bus_mutex == NULL) {
        return -1;
    }
    osStatus_t rc = osMutexAcquire(g_bus_mutex, 0);
    if (rc == osErrorResource || rc == osErrorTimeout) {
        return SENSOR_DRV_BUSY;
    }
    return rc == osOK ? 0 : -1;
}

static void bus_unlock(void)
{
    (void)osMutexRelease(g_bus_mutex);
}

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
            printf("%s I2C1 probe SHT31 0x%02X: no ACK\r\n", SENSOR_TAG, APP_SHT3X_ADDR);
        }
        if (i2c_write(0x45, cmd, 2) == 0) {
            g_sht_addr = 0x45;
            printf("%s I2C1 probe SHT31 0x45: ACK (using alt addr 0x45)\r\n", SENSOR_TAG);
            osDelay(APP_SHT3X_RESET_WAIT_MS);
            return 0;
        }
        if (verbose) {
            printf("%s I2C1 probe SHT31 0x45: no ACK\r\n", SENSOR_TAG);
        }
        return -1;
    }
    printf("%s I2C1 probe SHT31 0x%02X: ACK\r\n", SENSOR_TAG, APP_SHT3X_ADDR);
    osDelay(APP_SHT3X_RESET_WAIT_MS);
    return 0;
}

static int sht31_init(void)
{
    return sht31_init_quiet(1);
}

static int sht3x_read_locked(double *temp_c, double *humi_rh)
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
        HDF_LOGE("%s SHT31 write meas cmd failed", SENSOR_TAG);
        return -3;
    }
    osDelay(APP_SHT3X_MEAS_WAIT_MS);
    if (i2c_read(g_sht_addr, buf, 6) != 0) {
        HDF_LOGE("%s SHT31 read data failed", SENSOR_TAG);
        return -3;
    }

    /* 温度：buf[0..1] + CRC(buf[0..1])；湿度：buf[3..4] + CRC(buf[3..4]) */
    if (sht31_crc8(&buf[0], 2) != buf[2]) {
        HDF_LOGE("%s SHT31 temp CRC mismatch: calc 0x%02X recv 0x%02X", SENSOR_TAG, sht31_crc8(&buf[0], 2), buf[2]);
        return -4;
    }
    if (sht31_crc8(&buf[3], 2) != buf[5]) {
        HDF_LOGE("%s SHT31 humi CRC mismatch: calc 0x%02X recv 0x%02X", SENSOR_TAG, sht31_crc8(&buf[3], 2), buf[5]);
        return -4;
    }

    raw_t = (uint16_t)(((uint16_t)buf[0] << 8) | buf[1]);
    raw_h = (uint16_t)(((uint16_t)buf[3] << 8) | buf[4]);

    /* 数据手册换算公式（厂商 sht3x.c 相同；厂商样例额外 -2℃ 为课堂标定，此处按手册默认偏移 0） */
    *temp_c = -45.0 + 175.0 * (double)raw_t / 65535.0 + APP_SHT3X_CAL_OFFSET;
    *humi_rh = 100.0 * (double)raw_h / 65535.0;
    return 0;
}

int sht3x_read(double *temp_c, double *humi_rh)
{
    int rc = bus_try_lock();
    if (rc != 0) {
        return rc;
    }
    rc = sht3x_read_locked(temp_c, humi_rh);
    bus_unlock();
    return rc;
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
        printf("%s I2C1 probe LIS2DH12 0x%02X: no ACK\r\n", SENSOR_TAG, APP_LIS2DH12_ADDR);
        if (i2c_write_read(0x18, &alt_reg, 1, &alt_who, 1) == 0) {
            printf("%s I2C1 probe LIS2DH12 0x18: ACK WHO_AM_I=0x%02X\r\n", SENSOR_TAG, alt_who);
        } else {
            printf("%s I2C1 probe LIS2DH12 0x18: no ACK\r\n", SENSOR_TAG);
        }
        return -1;
    }
    printf("%s I2C1 probe LIS2DH12 0x%02X: ACK WHO_AM_I=0x%02X\r\n", SENSOR_TAG, APP_LIS2DH12_ADDR, who);
    if (who != APP_LIS2DH12_WHO_AM_I) {
        printf("%s LIS2DH12 WHO_AM_I mismatch (expect 0x%02X)\r\n", SENSOR_TAG, APP_LIS2DH12_WHO_AM_I);
        return -1;
    }
    /* CTRL_REG1=0x47: ODR=50Hz, 正常模式(HR), XYZ 三轴使能
     * CTRL_REG4=0x88: BDU=1（高低字节同步更新，防止读撕裂）, FS=±2g, HR=1（12bit） */
    if (lis2dh12_write_reg(LIS2DH12_REG_CTRL_REG1, APP_LIS2DH12_CTRL_REG1) != 0 ||
        lis2dh12_write_reg(LIS2DH12_REG_CTRL_REG4, APP_LIS2DH12_CTRL_REG4) != 0) {
        printf("%s LIS2DH12 config failed\r\n", SENSOR_TAG);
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

static int lis2dh12_read_g_locked(double *ax, double *ay, double *az)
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
        HDF_LOGE("%s LIS2DH12 read XYZ failed", SENSOR_TAG);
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

int lis2dh12_read_g(double *ax, double *ay, double *az)
{
    int rc = bus_try_lock();
    if (rc != 0) {
        return rc;
    }
    rc = lis2dh12_read_g_locked(ax, ay, az);
    bus_unlock();
    return rc;
}

/* ========================================================================= */
/* NFC NT3H1X（NTAG I2C plus，Type 2 Tag 被动双接口）                          */
/* ========================================================================= */
/* 与厂商 NT3H.c 相同的访问协议：写 1 字节寄存器地址（用户页从 0x01 开始），
 * 再连续读 16 字节（一页）。注意 NT3H 的 SRAM 直通区(0xF8)仅在 RF 场存在时有效，
 * 这里访问的是 EEPROM 用户区，手机贴近时写入、STM32 通过 I2C 轮询读取。 */
static int nfc_read_locked(uint8_t *buf, size_t len)
{
    uint8_t page[APP_NFC_PAGE_SIZE];
    if (g_i2c == NULL || buf == NULL || len == 0 || len > NFC_USER_BYTES) {
        return -1;
    }
    for (size_t offset = 0; offset < len; offset += sizeof(page)) {
        uint8_t reg = (uint8_t)(APP_NFC_USER_START_REG + offset / sizeof(page));
        size_t left = len - offset;
        if (i2c_write_read(APP_NFC_I2C_ADDR, &reg, 1, page, sizeof(page)) != 0) {
            return -2;
        }
        memcpy(buf + offset, page, left < sizeof(page) ? left : sizeof(page));
    }
    return 0;
}

int nfc_read_user(uint8_t *buf, size_t len)
{
    int rc = bus_try_lock();
    if (rc != 0) {
        return rc;
    }
    rc = nfc_read_locked(buf, len);
    bus_unlock();
    return rc;
}

/* 写一页（16 字节）：[reg, data0..15] */
static int nfc_write_page(uint8_t page, const uint8_t *page_data)
{
    uint8_t buf[APP_NFC_PAGE_SIZE + 1];
    if (g_i2c == NULL || page_data == NULL || page >= APP_NFC_READ_PAGES) {
        return -1;
    }
    buf[0] = (uint8_t)(APP_NFC_USER_START_REG + page);
    memcpy(&buf[1], page_data, APP_NFC_PAGE_SIZE);
    if (i2c_write(APP_NFC_I2C_ADDR, buf, sizeof(buf)) != 0) {
        return -1;
    }
    return osDelay(APP_NFC_WRITE_WAIT_MS) == osOK ? 0 : -1;
}

static const uint8_t g_nfc_empty[NFC_USER_BYTES] = {0x03, 0x00, 0xFE};

/* 写前复读用于检测 RF 更改；写后复读要核对全部四页，不能只检查长度。 */
static int nfc_verify_locked(const uint8_t *expected)
{
    uint8_t actual[NFC_USER_BYTES];
    if (nfc_read_locked(actual, sizeof(actual)) != 0) {
        return -1;
    }
    return memcmp(actual, expected, sizeof(actual)) == 0 ? 0 : -1;
}

static int nfc_store_locked(const uint8_t *image)
{
    /* 先发布空 TLV，避免读到带有效长度的半条记录。清空时无需再次写首页。 */
    if (nfc_write_page(0, g_nfc_empty) != 0) {
        return -1;
    }
    for (uint8_t p = 1; p < APP_NFC_READ_PAGES; ++p) {
        if (nfc_write_page(p, image + p * APP_NFC_PAGE_SIZE) != 0) {
            return -1;
        }
    }
    if (image != g_nfc_empty && nfc_write_page(0, image) != 0) {
        return -1;
    }
    return nfc_verify_locked(image);
}

/* wifi_cfg_t 不含设备 ID。只信任本机服务写入且整区回读通过的最后一份
 * 导航镜像；不可从标签上的 d= 或两次相同的读取结果学习身份。冷启动
 * 丢失证据时拒绝覆盖已有控制台，即使它符合 URI 模板。仅在总线锁内访问。 */
static uint8_t g_owned_nav[NFC_USER_BYTES];

/* 解析器只负责 TLV 本身；不把带有其它数据的尾区视作自有记录。 */
static int nfc_zero_tail(const uint8_t *buf)
{
    for (size_t i = 3u + buf[1]; i < NFC_USER_BYTES; ++i) {
        if (buf[i] != 0) {
            return 0;
        }
    }
    return 1;
}

/* 与配网服务一致：只允许当前控制台的 HTTPS 导航，显式 :80 会省略。 */
static int nfc_local_console(const char *uri)
{
    const char *base = CONSOLE_BASE_URL;
    const char *host;
    if (strncmp(base, "https://", 8) == 0) {
        host = base + 8;
    } else if (strncmp(base, "http://", 7) == 0) {
        host = base + 7;
    } else {
        return 0;
    }
    size_t n = strcspn(host, "/?#");
    if (n > 3 && memcmp(host + n - 3, ":80", 3) == 0) {
        n -= 3;
    }
    /* 仅在 nfc_ndef_parse 已校验 https://、路径字符和非空 ID 后调用。 */
    const char *path = strchr(uri + 8, '/');
    return n > 0 && strlen(uri) <= 48 && path != NULL && (size_t)(path - (uri + 8)) == n &&
           memcmp(uri + 8, host, n) == 0 && strncmp(path, "/console?d=", 11) == 0;
}

static int nfc_navigation_valid(const uint8_t *image)
{
    nfc_rec_type_t type;
    char uri[NFC_USER_BYTES];
    if (nfc_ndef_parse(image, NFC_USER_BYTES, &type, uri, sizeof(uri), NULL, 0) != NFC_OK ||
        !nfc_zero_tail(image)) {
        return 0;
    }
    return type == NFC_REC_SETUP_URI || (type == NFC_REC_CONSOLE_URI && nfc_local_console(uri));
}

static int nfc_can_replace_locked(const uint8_t *buf)
{
    if (buf[0] == 0 || buf[0] == 0xFF) {
        /* 只有全 00 或全 FF 才是未格式化的空白区。 */
        for (size_t i = 1; i < NFC_USER_BYTES; ++i) {
            if (buf[i] != buf[0]) {
                return 0;
            }
        }
        return 1;
    }
    if (memcmp(buf, g_nfc_empty, NFC_USER_BYTES) == 0) {
        return 1;
    }
    if (g_owned_nav[0] != 0) {
        /* 包括主机、端口、完整设备 ID、终结符和尾区；不可只匹配前缀。 */
        return memcmp(buf, g_owned_nav, NFC_USER_BYTES) == 0;
    }
    /* 无自有镜像时，仅允许无设备身份的单条 setup 引导，不能认领控制台。 */
    nfc_rec_type_t type;
    return nfc_ndef_parse(buf, NFC_USER_BYTES, &type, NULL, 0, NULL, 0) == NFC_OK &&
           type == NFC_REC_SETUP_URI && nfc_zero_tail(buf);
}

int sensor_drv_nfc_write_record(const uint8_t *data, size_t len)
{
    uint8_t image[NFC_USER_BYTES] = {0};
    uint8_t current[NFC_USER_BYTES];
    int rc = -1;
    if (data == NULL || len == 0 || len > sizeof(image)) {
        return -1;
    }
    memcpy(image, data, len);
    if (!nfc_navigation_valid(image) || bus_lock() != 0) {
        return -1;
    }
    if (g_nfc_ok && nfc_read_locked(current, sizeof(current)) == 0 &&
        nfc_can_replace_locked(current) && nfc_verify_locked(current) == 0) {
        rc = nfc_store_locked(image);
        if (rc == 0) {
            memcpy(g_owned_nav, image, sizeof(g_owned_nav));
        }
    }
    bus_unlock();
    return rc;
}

static int nfc_read_unlock_locked(uint8_t *buf)
{
    if (!g_nfc_ok || nfc_read_locked(buf, NFC_USER_BYTES) != 0) {
        return -1;
    }
    return buf[0] == 0x03 && nfc_ndef_is_unlock_only(buf, NFC_USER_BYTES) && nfc_zero_tail(buf);
}

int nfc_poll_unlock(void)
{
    uint8_t buf[NFC_USER_BYTES];
    int rc = bus_try_lock();
    if (rc != 0) {
        return rc == SENSOR_DRV_BUSY ? 0 : rc;
    }
    rc = nfc_read_unlock_locked(buf); /* 仅提示，不能据此解锁。 */
    bus_unlock();
    return rc;
}

int sensor_drv_nfc_clear_record(void)
{
    uint8_t buf[NFC_USER_BYTES];
    int rc = -1;
    if (bus_lock() != 0) {
        return -1;
    }
    /* 排队期间手机可能已换记录；worker 必须重新校验并复读，再写四页验清。 */
    if (nfc_read_unlock_locked(buf) == 1 && nfc_verify_locked(buf) == 0) {
        rc = nfc_store_locked(g_nfc_empty);
        if (rc == 0) {
            memset(g_owned_nav, 0, sizeof(g_owned_nav));
        }
    }
    bus_unlock();
    return rc;
}

int nfc_clear_user(void)
{
    return sensor_drv_nfc_clear_record(); /* 旧入口不能绕过签收检查。 */
}

/* ========================================================================= */
/* 蜂鸣器：HDF PWM1 → TIM13_CH1 → PF8，4kHz                                     */
/* ========================================================================= */
int buzzer_init(void)
{
    struct PwmConfig cfg;

    g_pwm = PwmOpen(APP_PWM_NUM);
    if (g_pwm == NULL) {
        HDF_LOGE("%s PwmOpen(%d) failed", SENSOR_TAG, APP_PWM_NUM);
        return -1;
    }
    memset(&cfg, 0, sizeof(cfg));
    cfg.period = APP_PWM_PERIOD_NS;     /* 250000ns → 4kHz */
    cfg.duty = APP_PWM_SILENT_DUTY_NS;  /* 初始静音 */
    cfg.number = 0;                     /* 无限个方波 */
    cfg.polarity = PWM_NORMAL_POLARITY;
    cfg.status = PWM_ENABLE_STATUS;
    if (PwmSetConfig(g_pwm, &cfg) != 0) {
        printf("%s PwmSetConfig(PWM%d) failed\r\n", SENSOR_TAG, APP_PWM_NUM);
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
        HDF_LOGE("%s PwmSetDuty failed ret=%ld", SENSOR_TAG, (long)ret);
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
    return led_warm_set(0);
}

int led_warm_set(int on)
{
    uint16_t level = on ? APP_GPIO_LED_WARM_ACTIVE_LEVEL : !APP_GPIO_LED_WARM_ACTIVE_LEVEL;
    return GpioWrite(APP_GPIO_LED_WARM, level) == 0 ? 0 : -1;
}

int fan_set(int on)
{
#if APP_FAN_ENABLE
    uint16_t level = on ? APP_GPIO_FAN_ACTIVE_LEVEL : !APP_GPIO_FAN_ACTIVE_LEVEL;
    return GpioWrite(APP_GPIO_FAN, level) == 0 ? 0 : -1;
#else
    (void)on;
    return -2; /* 未启用，禁止访问 PA8 */
#endif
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

int key1_is_pressed(void)
{
    uint16_t val;
    return GpioRead(APP_GPIO_KEY1, &val) == 0 && val == APP_KEY1_PRESSED_LEVEL;
}

/* 面板仅做硬件初始化，文字绘制和页面刷新统一由 display 接管。 */
int oled_init(void)
{
    OledInit();
    return 0;
}

int oled_show_line(int line, const char *text)
{
    if (line < 0 || line >= APP_OLED_LINES || text == NULL) {
        return -1;
    }
    display_set_text_line(line, text);
    return 0;
}

/* ========================================================================= */
/* 统一初始化/去初始化                                                        */
/* ========================================================================= */
/* MCU reset (SWD flash/reset) during an I2C read can leave a slave holding SDA
 * low; the STM32 peripheral then reports timeout/no-ACK on every probe. Before
 * opening the HDF bus, release PB8/PB9 from AF4 and clock SCL nine times with
 * SDA high-impedance, then generate a STOP and hand the pins back to AF4. */
static void i2c_bus_recover(void)
{
    volatile uint32_t *const rcc_ahb1enr = (volatile uint32_t *)0x40023830u;
    volatile uint32_t *const gpiob = (volatile uint32_t *)0x40020400u;

    *rcc_ahb1enr |= 1u << 1; /* GPIOB clock */
    (void)*rcc_ahb1enr;
    gpiob[0] = (gpiob[0] & ~((3u << 16) | (3u << 18))) | (1u << 16); /* PB8 out, PB9 in */
    gpiob[1] |= 1u << 8;  /* PB8 open-drain */
    gpiob[2] = (gpiob[2] & ~((3u << 16) | (3u << 18))) | (1u << 16) | (1u << 18);
    gpiob[5] |= 1u << 8;  /* SCL high (released) */

    for (int i = 0; i < 9; ++i) {
        gpiob[5] &= ~(1u << 8); /* SCL low */
        osDelay(1);
        gpiob[5] |= 1u << 8;    /* SCL high */
        osDelay(1);
    }
    /* STOP: take SDA low, raise SCL, then release SDA high. */
    gpiob[0] = (gpiob[0] & ~(3u << 18)) | (1u << 18); /* PB9 out */
    gpiob[1] |= (1u << 8) | (1u << 9);                /* both open-drain */
    gpiob[5] |= 1u << 8;
    gpiob[5] &= ~(1u << 9);
    osDelay(1);
    gpiob[5] |= (1u << 8) | (1u << 9);
    osDelay(1);
    /* Hand PB8/PB9 back as AF4 open-drain for the HDF I2C1 peripheral. */
    gpiob[3] = (gpiob[3] & ~0xFFu) | 0x44u; /* AFRH: pin8=AF4, pin9=AF4 */
    gpiob[0] = (gpiob[0] & ~((3u << 16) | (3u << 18))) | (2u << 16) | (2u << 18);
}

static int sensor_i2c_init_locked(void)
{
    if (g_i2c != NULL) {
        return 0;
    }
    i2c_bus_recover();
    g_i2c = I2cOpen(APP_I2C_BUS_NUM);
    if (g_i2c == NULL) {
        HDF_LOGE("%s I2cOpen(%d) failed", SENSOR_TAG, APP_I2C_BUS_NUM);
        return -1;
    }

    g_sht_retry_cnt = 0;
    g_sht_ok = (sht31_init() == 0) ? 1 : 0;
    g_lis_ok = (lis2dh12_init() == 0) ? 1 : 0;
    /* NFC 无法主动探测芯片 ID（读制造数据需额外时序），通过一次用户区读取判断是否在线 */
    {
        uint8_t tmp[APP_NFC_PAGE_SIZE];
        g_nfc_ok = (nfc_read_locked(tmp, sizeof(tmp)) == 0) ? 1 : 0;
        if (g_nfc_ok) {
            printf("%s I2C1 probe NFC(NT3H) 0x%02X: ACK\r\n", SENSOR_TAG, APP_NFC_I2C_ADDR);
        } else {
            printf("%s I2C1 probe NFC(NT3H) 0x%02X: no ACK, unlock by NFC disabled\r\n", SENSOR_TAG, APP_NFC_I2C_ADDR);
        }
    }
    /* 额外单次汇总已响应候选地址（避免对 0x08..0x77 全扫触发 112 次 HAL 超时刷屏） */
    {
        uint8_t dummy = 0;
        int slcd_ok = (i2c_read(0x3D, &dummy, 1) == 0) ? 1 : 0;
        printf("%s I2C1 scan found:%s%s%s%s%s\r\n", SENSOR_TAG,
               g_sht_ok ? ((g_sht_addr == 0x45) ? " 0x45" : " 0x44") : "",
               g_lis_ok ? " 0x19" : "",
               slcd_ok ? " 0x3D" : "",
               g_nfc_ok ? " 0x55" : "",
               (!g_sht_ok && !g_lis_ok && !slcd_ok && !g_nfc_ok) ? " (none)" : "");
    }

    return 0;
}

int sensor_drv_init(void)
{
    int rc = -1;
    if (g_bus_mutex == NULL) {
        g_bus_mutex = osMutexNew(NULL);
    }
    if (bus_lock() == 0) {
        rc = sensor_i2c_init_locked();
        bus_unlock();
    }

    /* GPIO、PWM 和 SPI 面板不依赖 I2C；总线失败时也可提示错误。 */
    if (buzzer_init() != 0) {
        printf("%s buzzer(PWM%d) init failed\r\n", SENSOR_TAG, APP_PWM_NUM);
    }
    if (led_init() != 0) {
        HDF_LOGE("%s LED init failed", SENSOR_TAG);
    }
#if APP_FAN_ENABLE
    if (fan_set(0) != 0) {
        HDF_LOGE("%s fan init failed", SENSOR_TAG);
    }
#endif
    oled_init();

    printf("%s init done: sht31=%d lis2dh12=%d nfc=%d pwm=%d\r\n", SENSOR_TAG,
           g_sht_ok, g_lis_ok, g_nfc_ok, (g_pwm != NULL) ? 1 : 0);
    return rc;
}

void sensor_drv_deinit(void)
{
#if APP_FAN_ENABLE
    (void)fan_set(0);
#endif
    if (g_pwm != NULL) {
        if (g_buzzer_on != 0) {
            (void)PwmSetDuty(g_pwm, APP_PWM_SILENT_DUTY_NS);
        }
        PwmClose(g_pwm);
        g_pwm = NULL;
    }
    g_buzzer_on = 0;
    if (bus_lock() != 0) {
        return;
    }
    if (g_i2c != NULL) {
        I2cClose(g_i2c);
        g_i2c = NULL;
    }
    g_sht_ok = 0;
    g_lis_ok = 0;
    g_nfc_ok = 0;
    bus_unlock();
}
