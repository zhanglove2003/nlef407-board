/*
 * firmware/stubs/gpio_if.h — 主机侧语法检查用最小 stub
 * 真实文件：openharmony-v4.0-release/drivers/hdf_core/framework/include/platform/gpio_if.h
 * 已核对真实原型：
 *   int32_t GpioRead(uint16_t gpio, uint16_t *val);
 *   int32_t GpioWrite(uint16_t gpio, uint16_t val);
 */
#ifndef GPIO_IF_H
#define GPIO_IF_H

#include "platform_if.h"

#ifdef __cplusplus
extern "C" {
#endif

int32_t GpioRead(uint16_t gpio, uint16_t *val);
int32_t GpioWrite(uint16_t gpio, uint16_t val);

#ifdef __cplusplus
}
#endif

#endif /* GPIO_IF_H */