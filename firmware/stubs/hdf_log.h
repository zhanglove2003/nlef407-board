/*
 * firmware/stubs/hdf_log.h — 主机侧语法检查用最小 stub
 * 真实文件：openharmony-v4.0-release/drivers/hdf_core/interfaces/inner_api/utils/hdf_log.h
 * 真实 liteos_m 适配层（drivers/hdf_core/adapter/khdf/liteos_m/osal/include/hdf_log_adapter.h）：
 *   int hal_trace_printf(int attr, const char *fmt, ...) __attribute__((weak));
 *   #define HDF_LOGI_WRAPPER(fmt, arg...) PRINTF(4, "[HDF:I/" LOG_TAG "]" fmt "\n", ##arg)
 * 即真实宏会使用全部参数，但 hal_trace_printf 未声明 printf 格式属性。
 * 这里默认同样不加 format 属性（与真实构建行为一致，避免 int32_t 在 arm-none-eabi
 * newlib 下为 long int 而 %d 报 -Wformat 的差异）；定义 HDF_STUB_STRICT_FORMAT 可开启
 * 额外格式串严格审计。
 */
#ifndef HDF_LOG_H
#define HDF_LOG_H

#include <stdio.h>

#ifdef HDF_STUB_STRICT_FORMAT
static inline void __attribute__((format(printf, 1, 2))) hdf_stub_log(const char *fmt, ...)
{
    (void)fmt;
}
#else
static inline void hdf_stub_log(const char *fmt, ...)
{
    (void)fmt;
}
#endif

#ifndef HDF_LOGE
#define HDF_LOGE(fmt, ...) hdf_stub_log(fmt, ##__VA_ARGS__)
#endif
#ifndef HDF_LOGW
#define HDF_LOGW(fmt, ...) hdf_stub_log(fmt, ##__VA_ARGS__)
#endif
#ifndef HDF_LOGI
#define HDF_LOGI(fmt, ...) hdf_stub_log(fmt, ##__VA_ARGS__)
#endif
#ifndef HDF_LOGD
#define HDF_LOGD(fmt, ...) hdf_stub_log(fmt, ##__VA_ARGS__)
#endif

#endif /* HDF_LOG_H */