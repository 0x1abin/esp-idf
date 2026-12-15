#pragma once
#include "FreeRTOS.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct sf_sem *SemaphoreHandle_t;
SemaphoreHandle_t xSemaphoreCreateRecursiveMutex(void);
SemaphoreHandle_t xSemaphoreCreateMutex(void);
SemaphoreHandle_t xSemaphoreCreateBinary(void);
SemaphoreHandle_t xSemaphoreCreateCounting(UBaseType_t max, UBaseType_t initial);
BaseType_t xSemaphoreTake(SemaphoreHandle_t sem, TickType_t timeout);
BaseType_t xSemaphoreGive(SemaphoreHandle_t sem);
BaseType_t xSemaphoreTakeFromISR(SemaphoreHandle_t sem, BaseType_t *woken);
BaseType_t xSemaphoreGiveFromISR(SemaphoreHandle_t sem, BaseType_t *woken);
#define xSemaphoreTakeRecursive xSemaphoreTake
#define xSemaphoreGiveRecursive xSemaphoreGive
void vSemaphoreDelete(SemaphoreHandle_t sem);
#ifdef __cplusplus
}
#endif
#ifdef __cplusplus
extern "C" {
#endif
SemaphoreHandle_t xSemaphoreCreateCountingStatic(unsigned, unsigned, StaticSemaphore_t *);
#define xSemaphoreCreateBinaryStatic(p) xSemaphoreCreateCountingStatic(1, 0, p)
SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t *);
SemaphoreHandle_t xSemaphoreCreateRecursiveMutexStatic(StaticSemaphore_t *);
UBaseType_t uxSemaphoreGetCount(SemaphoreHandle_t);
#define uxSemaphoreGetCountFromISR uxSemaphoreGetCount
struct rt_thread *xSemaphoreGetMutexHolder(SemaphoreHandle_t);
#define xSemaphoreGetMutexHolderFromISR xSemaphoreGetMutexHolder
BaseType_t xSemaphoreGetStaticBuffer(SemaphoreHandle_t, StaticSemaphore_t **);
#ifdef __cplusplus
}
#endif
