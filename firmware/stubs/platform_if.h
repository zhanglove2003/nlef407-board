/*
 * firmware/stubs/platform_if.h — 主机侧语法检查用最小 stub
 * 对应真实文件：openharmony-v4.0-release/drivers/hdf_core/framework/include/platform/platform_if.h
 * 仅用于 arm-none-eabi-gcc -fsyntax-only 静态检查，不参与真实固件链接。
 */
#ifndef PLATFORM_IF_H
#define PLATFORM_IF_H

#include <stdint.h>
#include <stddef.h>

typedef void *DevHandle;

#endif /* PLATFORM_IF_H */