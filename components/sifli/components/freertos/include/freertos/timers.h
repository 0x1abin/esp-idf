// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "FreeRTOS.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct sf_timer *TimerHandle_t;
typedef void (*TimerCallbackFunction_t)(TimerHandle_t);
TimerHandle_t xTimerCreate(const char *, TickType_t, BaseType_t, void *, TimerCallbackFunction_t);
BaseType_t xTimerStart(TimerHandle_t, TickType_t);
#define xTimerReset xTimerStart
BaseType_t xTimerStop(TimerHandle_t, TickType_t);
BaseType_t xTimerDelete(TimerHandle_t, TickType_t);
BaseType_t xTimerChangePeriod(TimerHandle_t, TickType_t period, TickType_t wait);
BaseType_t xTimerIsTimerActive(TimerHandle_t);
void *pvTimerGetTimerID(TimerHandle_t);
void vTimerSetTimerID(TimerHandle_t, void *);
#ifdef __cplusplus
}
#endif
#ifdef __cplusplus
extern "C" {
#endif
typedef void (*PendedFunction_t)(void *, uint32_t);
TimerHandle_t xTimerCreateStatic(const char *, TickType_t, BaseType_t, void *, TimerCallbackFunction_t,
                                 StaticTimer_t *);
BaseType_t xTimerPendFunctionCall(PendedFunction_t, void *, uint32_t, TickType_t);
BaseType_t xTimerPendFunctionCallFromISR(PendedFunction_t, void *, uint32_t, BaseType_t *);
BaseType_t xTimerStartFromISR(TimerHandle_t, BaseType_t *);
#define xTimerResetFromISR xTimerStartFromISR
BaseType_t xTimerStopFromISR(TimerHandle_t, BaseType_t *);
BaseType_t xTimerChangePeriodFromISR(TimerHandle_t, TickType_t, BaseType_t *);
#ifdef __cplusplus
}
#endif
