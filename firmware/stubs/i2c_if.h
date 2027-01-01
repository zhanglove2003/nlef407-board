/*
 * firmware/stubs/i2c_if.h — 主机侧语法检查用最小 stub
 * 真实文件：openharmony-v4.0-release/drivers/hdf_core/framework/include/platform/i2c_if.h
 * 已核对真实 struct I2cMsg（addr/buf/len/flags）与 I2C_FLAG_READ 枚举。
 */
#ifndef I2C_IF_H
#define I2C_IF_H

#include "platform_if.h"

#ifdef __cplusplus
extern "C" {
#endif

struct I2cMsg {
    uint16_t addr;
    uint8_t *buf;
    uint16_t len;
    uint16_t flags;
};

enum I2cFlag {
    I2C_FLAG_READ          = (0x1 << 0),
    I2C_FLAG_ADDR_10BIT    = (0x1 << 4),
    I2C_FLAG_DMA           = (0x1 << 9),
    I2C_FLAG_READ_NO_ACK   = (0x1 << 11),
    I2C_FLAG_IGNORE_NO_ACK = (0x1 << 12),
    I2C_FLAG_NO_START      = (0x1 << 13),
    I2C_FLAG_STOP          = (0x1 << 14)
};

DevHandle I2cOpen(uint16_t num);
void I2cClose(DevHandle handle);
int32_t I2cTransfer(DevHandle handle, struct I2cMsg *msgs, int16_t count);

#ifdef __cplusplus
}
#endif

#endif /* I2C_IF_H */