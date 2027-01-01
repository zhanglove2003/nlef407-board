/*
 * firmware/stubs/pwm_if.h — 主机侧语法检查用最小 stub
 * 真实文件：openharmony-v4.0-release/drivers/hdf_core/framework/include/platform/pwm_if.h
 * 已核对真实结构体字段与宏取值（PwmConfig: duty/period/number/polarity/status）。
 */
#ifndef PWM_IF_H
#define PWM_IF_H

#include "platform_if.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PWM_NORMAL_POLARITY   0
#define PWM_INVERTED_POLARITY 1
#define PWM_DISABLE_STATUS    0
#define PWM_ENABLE_STATUS     1

#pragma pack(push, 4)
struct PwmConfig {
    uint32_t duty;
    uint32_t period;
    uint32_t number;
    uint8_t polarity;
    uint8_t status;
};
#pragma pack(pop)

DevHandle PwmOpen(uint32_t num);
void PwmClose(DevHandle handle);
int32_t PwmSetPeriod(DevHandle handle, uint32_t period);
int32_t PwmSetDuty(DevHandle handle, uint32_t duty);
int32_t PwmSetPolarity(DevHandle handle, uint8_t polarity);
int32_t PwmEnable(DevHandle handle);
int32_t PwmDisable(DevHandle handle);
int32_t PwmSetConfig(DevHandle handle, struct PwmConfig *config);
int32_t PwmGetConfig(DevHandle handle, struct PwmConfig *config);

#ifdef __cplusplus
}
#endif

#endif /* PWM_IF_H */