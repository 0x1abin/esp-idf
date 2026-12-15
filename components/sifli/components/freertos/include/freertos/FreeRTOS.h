#pragma once
#include "sdkconfig.h"
#include <stdio.h>
#include "esp_err.h"
#include "esp_attr.h"
#include "esp_bit_defs.h"
#include "esp_system.h"
#include "esp_compiler.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <assert.h>
typedef int BaseType_t;
typedef unsigned UBaseType_t;
typedef uint32_t TickType_t;
typedef uint8_t StackType_t;
#define portMAX_DELAY UINT32_MAX
#define portTICK_PERIOD_MS 1
#define configTICK_RATE_HZ CONFIG_FREERTOS_HZ
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))
#define pdTRUE 1
#define pdFALSE 0
#define pdPASS pdTRUE
#define pdFAIL pdFALSE
#define configASSERT assert
#define tskNO_AFFINITY 0x7fffffff
#define tskIDLE_PRIORITY 0

#define configMAX_PRIORITIES 25
#define configSUPPORT_STATIC_ALLOCATION 1
#define configSUPPORT_DYNAMIC_ALLOCATION 1
#define portNUM_PROCESSORS 1
#define portBYTE_ALIGNMENT 8
#define pdTICKS_TO_MS(ticks) (ticks)
#define portMUX_INITIALIZER_UNLOCKED {0, 0}
typedef struct {
    unsigned depth;
    long saved;
} portMUX_TYPE;
typedef struct {
    void *next, *prev;
} StaticList_t;
typedef union {
    uint64_t align;
    uint8_t storage[96];
} StaticQueue_t;
#ifdef __cplusplus
extern "C" {
#endif
void sf_lock(portMUX_TYPE *mux);
void sf_unlock(portMUX_TYPE *mux);
void sf_schedule(void);
BaseType_t xPortInIsrContext(void);
#ifdef __cplusplus
}
#endif
#define portENTER_CRITICAL sf_lock
#define portEXIT_CRITICAL sf_unlock
#define taskENTER_CRITICAL sf_lock
#define taskEXIT_CRITICAL sf_unlock
#define portENTER_CRITICAL_ISR sf_lock
#define portEXIT_CRITICAL_ISR sf_unlock
#define portMUX_INITIALIZE(m) (*(m) = (portMUX_TYPE)portMUX_INITIALIZER_UNLOCKED)
#define portYIELD_WITHIN_API() sf_schedule()
#define portYIELD_FROM_ISR(...) sf_schedule()
#define configMAX_TASK_NAME_LEN 16
#define configRUN_TIME_COUNTER_TYPE uint64_t
#define configTASK_NOTIFICATION_ARRAY_ENTRIES 4
#define configUSE_QUEUE_SETS 1
#define configUSE_TRACE_FACILITY 1
#define configUSE_STATS_FORMATTING_FUNCTIONS 1
#define configSTACK_DEPTH_TYPE uint32_t
#define INCLUDE_xTaskGetHandle 1
#define configGENERATE_RUN_TIME_STATS 1
#define taskYIELD() vTaskDelay(0)
typedef union {
    uint64_t align;
    uint8_t storage[512];
} StaticTask_t;
typedef union {
    uint64_t align;
    uint8_t storage[192];
} StaticSemaphore_t;
typedef union {
    uint64_t align;
    uint8_t storage[128];
} StaticTimer_t;
typedef StaticQueue_t StaticEventGroup_t;
typedef StaticQueue_t StaticStreamBuffer_t;
typedef StaticStreamBuffer_t StaticMessageBuffer_t;
