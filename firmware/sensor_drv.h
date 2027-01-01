/*
 * sensor_drv.h — 板载外设驱动适配层
 *
 * 覆盖：
 *   - SHT31 温湿度（I2C1 0x44，CRC8 校验 + 换算）
 *   - LIS2DH12 三轴加速度（I2C1 0x19，±2g / 50Hz HR 12bit，换算 g）
 *   - NFC NT3H1X（I2C1 0x55，Type 2 Tag 用户区读写、NDEF 签收）
 *   - 蜂鸣器（PF8 / TIM13_CH1，HDF PWM1，4kHz）
 *   - 暖白 LED（PF9）/ 蓝色 LED（PF10，系统使用）/ 可选风扇（PA8）
 *   - KEY0（PA0，高电平按下）/ KEY1（PE2，极性待实板核对）
 *   - OLED（初始化厂商面板，文本交给 display 刷新）
 *
 * 启动服务前须完成 sensor_drv_init()。监测任务只读轮询，配网 worker
 * 可写导航或验清签收；跨线程互斥，采样不等待 NFC 编程。
 */
#ifndef SENSOR_DRV_H
#define SENSOR_DRV_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* 初始化 I2C1/GPIO/PWM/OLED，并校验 SHT31 与 LIS2DH12 在线。返回 0 成功（部分外设缺失也返回 0，用日志提示） */
int sensor_drv_init(void);
void sensor_drv_deinit(void);

/* NFC 持有总线时采样返回忙，不等待编程，也不更新输出参数。 */
#define SENSOR_DRV_BUSY (-5)

/* ---- SHT31 ---- */
/* 成功返回 0，并把温度(℃)/湿度(%RH)写入出参；失败返回负值（CRC 错误 -4） */
int sht3x_read(double *temp_c, double *humi_rh);

/* ---- LIS2DH12 ---- */
/* 成功返回 0，输出三轴加速度（单位 g，静止水平放置时 az≈1.0） */
int lis2dh12_read_g(double *ax, double *ay, double *az);

/* ---- NFC NT3H1X ---- */
/* 读取用户区前 len 字节（1..64），成功返回 0，失败返回负值。 */
int nfc_read_user(uint8_t *buf, size_t len);
/* 只读：1=发现单条签收文本，0=未匹配或总线忙，负值=I/O 失败。
 * 只能触发异步请求；须等待 worker 验清成功后才可解锁。 */
int nfc_poll_unlock(void);
/* 仅 worker：重新确认签收、清空并回读四页。成功 0，非签收或失败为负。 */
int sensor_drv_nfc_clear_record(void);
int nfc_clear_user(void); /* 兼容入口，保护规则相同 */
/* 仅 worker：写导航 TLV（1..64 字节，补零）。允许空白、已验证的本机镜像
 * 或无其他自有镜像时的 setup。回读一致返回 0，冲突或失败为负。 */
int sensor_drv_nfc_write_record(const uint8_t *data, size_t len);

/* ---- 蜂鸣器（PWM1 / PF8 / TIM13_CH1 / 4kHz） ---- */
int buzzer_init(void);
int buzzer_set(int on); /* on=1 输出 4kHz 50% 方波；on=0 占空比 0（静音） */
int buzzer_get(void);   /* 当前是否鸣叫 */

/* ---- LED / 按键 ---- */
int led_init(void);
int led_warm_set(int on); /* PF9 高有效，写成功返回 0，失败返回负值 */
void led_blue_set(int on); /* PF10 由系统心跳占用 */
int fan_set(int on); /* 成功返回 0，写失败 -1，未启用 -2 */
int key0_is_pressed(void); /* 1=按下（PA0 高电平） */
int key1_is_pressed(void); /* 1=按下，读取失败返回 0 */

/* ---- OLED（厂商 oled.c 适配） ---- */
int oled_init(void);
/* 设置第 line 行（0..3）的文本，布局和刷新由 display 统一处理。 */
int oled_show_line(int line, const char *text);

#ifdef __cplusplus
}
#endif

#endif /* SENSOR_DRV_H */
