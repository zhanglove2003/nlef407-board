/*
 * sensor_drv.h — 板载外设驱动适配层
 *
 * 覆盖：
 *   - SHT31 温湿度（I2C1 0x44，CRC8 校验 + 换算）
 *   - LIS2DH12 三轴加速度（I2C1 0x19，±2g / 50Hz HR 12bit，换算 g）
 *   - NFC NT3H1X（I2C1 0x55，Type 2 Tag 用户区读取/清空，口令 UNLOCK:2026）
 *   - 蜂鸣器（PF8 / TIM13_CH1，HDF PWM1，4kHz）
 *   - 暖白 LED（PF9）/ 蓝色 LED（PF10）
 *   - KEY0（PA0，低电平按下）
 *   - OLED（复用厂商 drivers/oled 驱动，只做多行刷新适配层）
 *
 * 所有函数均为阻塞式，只允许在监测任务（单线程）中调用；
 * 初始化 sensor_drv_init() 必须在任务启动前完成。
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

/* ---- SHT31 ---- */
/* 成功返回 0，并把温度(℃)/湿度(%RH)写入出参；失败返回负值（CRC 错误 -4） */
int sht3x_read(double *temp_c, double *humi_rh);

/* ---- LIS2DH12 ---- */
/* 成功返回 0，输出三轴加速度（单位 g，静止水平放置时 az≈1.0） */
int lis2dh12_read_g(double *ax, double *ay, double *az);

/* ---- NFC NT3H1X ---- */
/* 读取用户区前 len 字节（最多 64 字节，4 页）；成功返回 0 */
int nfc_read_user(uint8_t *buf, size_t len);
/* 清空用户区（写入空 NDEF 记录并清零），成功返回 0 */
int nfc_clear_user(void);
/* 轮询：若读到解锁口令则清空标签并返回 1；未匹配返回 0；I2C 失败返回 -1 */
int nfc_poll_unlock(void);

/* ---- 蜂鸣器（PWM1 / PF8 / TIM13_CH1 / 4kHz） ---- */
int buzzer_init(void);
int buzzer_set(int on); /* on=1 输出 4kHz 50% 方波；on=0 占空比 0（静音） */
int buzzer_get(void);   /* 当前是否鸣叫 */

/* ---- LED / 按键 ---- */
int led_init(void);
void led_warm_set(int on); /* PF9 暖白 LED，高电平点亮 */
void led_blue_set(int on); /* PF10 蓝色 LED，高电平点亮 */
int key0_is_pressed(void); /* 1=按下（PA0 低电平） */

/* ---- OLED（厂商 oled.c 适配） ---- */
int oled_init(void);
/* 刷新第 line 行（0..3），text 为 ASCII 字符串，自动截断/补空格到 16 列 */
int oled_show_line(int line, const char *text);

#ifdef __cplusplus
}
#endif

#endif /* SENSOR_DRV_H */