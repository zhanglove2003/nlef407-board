#ifndef TEST_PROV_CMSIS_H
#define TEST_PROV_CMSIS_H
#include <stdint.h>
#include <pthread.h>
typedef pthread_mutex_t *osMutexId_t;
typedef struct { const char *name; unsigned stack_size; int priority; } osThreadAttr_t;
#define osWaitForever UINT32_MAX
#define osOK 0
#define osPriorityNormal 0
uint32_t osKernelGetTickCount(void);
uint32_t osKernelGetTickFreq(void);
uint32_t osKernelGetSysTimerCount(void);
osMutexId_t osMutexNew(void *attr);
int osMutexAcquire(osMutexId_t lock, uint32_t timeout);
int osMutexRelease(osMutexId_t lock);
void *osThreadNew(void (*fn)(void *), void *arg, const osThreadAttr_t *attr);
void osDelay(uint32_t ticks);
#endif
