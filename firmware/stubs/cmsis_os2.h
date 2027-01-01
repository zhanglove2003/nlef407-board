/*
 * firmware/stubs/cmsis_os2.h — 主机侧语法检查用最小 stub
 * 真实文件：openharmony-v4.0-release/kernel/liteos_m/kal/cmsis/cmsis_os2.h
 * 仅覆盖 firmware 使用的 RTOS2 API：osDelay / osThreadNew / osMutexNew /
 * osMutexAcquire / osMutexRelease 及相关类型。
 */
#ifndef CMSIS_OS2_H_
#define CMSIS_OS2_H_

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void *osThreadId_t;
typedef void *osMutexId_t;
typedef void *osSemaphoreId_t;
typedef void *osMessageQueueId_t;
typedef void *osEventFlagsId_t;
typedef void *osTimerId_t;

typedef enum {
    osOK = 0,
    osError = -1,
    osErrorTimeout = -2,
    osErrorResource = -3,
    osErrorParameter = -4,
    osErrorNoMemory = -5,
    osErrorISR = -6
} osStatus_t;

typedef enum {
    osPriorityNone = 0,
    osPriorityIdle = 1,
    osPriorityLow = 8,
    osPriorityBelowNormal = 16,
    osPriorityNormal = 24,
    osPriorityAboveNormal = 32,
    osPriorityHigh = 40,
    osPriorityRealtime = 48
} osPriority_t;

typedef struct {
    const char *name;
    uint32_t attr_bits;
    void *cb_mem;
    uint32_t cb_size;
    void *stack_mem;
    uint32_t stack_size;
    osPriority_t priority;
    uint32_t tz_module;
    uint32_t reserved;
} osThreadAttr_t;

typedef struct {
    const char *name;
    uint32_t attr_bits;
    void *cb_mem;
    uint32_t cb_size;
} osMutexAttr_t;

#define osWaitForever 0xFFFFFFFFU

osStatus_t osDelay(uint32_t ticks);
osThreadId_t osThreadNew(void (*func)(void *), void *argument, const osThreadAttr_t *attr);
osStatus_t osThreadTerminate(osThreadId_t thread_id);
osMutexId_t osMutexNew(const osMutexAttr_t *attr);
osStatus_t osMutexAcquire(osMutexId_t mutex_id, uint32_t timeout);
osStatus_t osMutexRelease(osMutexId_t mutex_id);

#ifdef __cplusplus
}
#endif

#endif /* CMSIS_OS2_H_ */