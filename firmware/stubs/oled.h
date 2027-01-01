/*
 * firmware/stubs/oled.h — 主机侧语法检查用最小 stub
 * 真实文件：device/board/newland/nlef407/liteos_m/drivers/oled/include/oled.h
 * 仅保留 firmware 使用的 OledInit / OledClear / OledShowString 接口。
 */
#ifndef __OLED_H
#define __OLED_H

#include <stdio.h>
#include <stdint.h>
#include "gpio_if.h"

#define OLED_MODE 0
#define FONT_SIZE 16
#define Max_Column 128
#define Max_Row 64
#define X_WIDTH 128
#define Y_WIDTH 64

void OledInit(void);
void OledClear(void);
void OledDisplayOn(void);
void OledDisplayOff(void);
void OledShowChar(uint8_t x, uint8_t y, uint8_t chr);
void OledShowString(uint8_t x, uint8_t y, const char *p);
void OledSetPos(uint8_t x, uint8_t y);
void OledWrByte(uint8_t dat, uint8_t cmd);
void OledDrawVerticalByte(uint8_t x, uint8_t y, uint8_t data);
void OledDrawBmp(uint8_t x0, uint8_t y0, uint8_t x1, uint8_t y1, uint8_t BMP[]);

#endif /* __OLED_H */