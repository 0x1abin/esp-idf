#pragma once
#include "FreeRTOS.h"
#include "list.h"
#include "esp_heap_caps.h"
#define vTaskSetTimeOutState vTaskInternalSetTimeOutState
#ifdef __cplusplus
extern "C" {
#endif
typedef void (*TaskFunction_t)(void *);
typedef struct rt_thread *TaskHandle_t;
BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, UBaseType_t priority,
                                   TaskHandle_t *out, BaseType_t core);
#define xTaskCreate(fn, name, size, arg, prio, out)                                                                    \
    xTaskCreatePinnedToCore(fn, name, size, arg, prio, out, tskNO_AFFINITY)
void vTaskDelete(TaskHandle_t task);
BaseType_t xTaskCreatePinnedToCoreWithCaps(TaskFunction_t, const char *, uint32_t, void *, UBaseType_t, TaskHandle_t *,
                                          BaseType_t, UBaseType_t);
#define xTaskCreateWithCaps(fn, name, size, arg, prio, out, caps) \
    xTaskCreatePinnedToCoreWithCaps(fn, name, size, arg, prio, out, tskNO_AFFINITY, caps)
#define vTaskDeleteWithCaps vTaskDelete
void vTaskSuspend(TaskHandle_t task);
void vTaskResume(TaskHandle_t task);
void vTaskDelay(TickType_t ticks);
BaseType_t xTaskDelayUntil(TickType_t *last, TickType_t interval);
#define vTaskDelayUntil xTaskDelayUntil
TickType_t xTaskGetTickCount(void);
#define xTaskGetTickCountFromISR xTaskGetTickCount
TaskHandle_t xTaskGetCurrentTaskHandle(void);
UBaseType_t uxTaskPriorityGet(TaskHandle_t task);
#define uxTaskPriorityGetFromISR uxTaskPriorityGet
UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t task);
typedef enum { eNoAction, eSetBits, eIncrement, eSetValueWithOverwrite, eSetValueWithoutOverwrite } eNotifyAction;
BaseType_t xTaskNotify(TaskHandle_t task, uint32_t value, eNotifyAction action);
BaseType_t xTaskNotifyFromISR(TaskHandle_t task, uint32_t value, eNotifyAction action, BaseType_t *woken);
BaseType_t xTaskNotifyWait(uint32_t clear_entry, uint32_t clear_exit, uint32_t *value, TickType_t timeout);
BaseType_t xTaskNotifyGive(TaskHandle_t task);
void vTaskNotifyGiveFromISR(TaskHandle_t task, BaseType_t *woken);
uint32_t ulTaskNotifyTake(BaseType_t clear, TickType_t timeout);
#ifdef __cplusplus
}
#endif
#include "queue.h"
#include "semphr.h"
#define xPortGetCoreID() 0
#define portENTER_CRITICAL_SAFE sf_lock
#define portEXIT_CRITICAL_SAFE sf_unlock
#ifdef __cplusplus
extern "C" {
#endif
typedef enum { eRunning, eReady, eBlocked, eSuspended, eDeleted, eInvalid } eTaskState;
typedef struct {
    TaskHandle_t xHandle;
    const char *pcTaskName;
    UBaseType_t xTaskNumber;
    eTaskState eCurrentState;
    UBaseType_t uxCurrentPriority, uxBasePriority;
    configRUN_TIME_COUNTER_TYPE ulRunTimeCounter;
    StackType_t *pxStackBase;
    UBaseType_t usStackHighWaterMark;
} TaskStatus_t;
TaskHandle_t xTaskCreateStaticPinnedToCore(TaskFunction_t, const char *, uint32_t, void *, UBaseType_t, StackType_t *,
                                           StaticTask_t *, BaseType_t);
#define xTaskCreateStatic(...) xTaskCreateStaticPinnedToCore(__VA_ARGS__, tskNO_AFFINITY)
void vTaskPrioritySet(TaskHandle_t, UBaseType_t);
eTaskState eTaskGetState(TaskHandle_t);
const char *pcTaskGetName(TaskHandle_t);
TaskHandle_t xTaskGetHandle(const char *);
#define uxTaskGetStackHighWaterMark2 uxTaskGetStackHighWaterMark
void vTaskList(char *buffer);
void vTaskGetRunTimeStats(char *buffer);
UBaseType_t uxTaskGetNumberOfTasks(void);
UBaseType_t uxTaskGetSystemState(TaskStatus_t *, UBaseType_t, configRUN_TIME_COUNTER_TYPE *);
BaseType_t xTaskNotifyIndexedFromISR(TaskHandle_t, unsigned, uint32_t, eNotifyAction, BaseType_t *);
BaseType_t xTaskNotifyAndQueryIndexedFromISR(TaskHandle_t, unsigned, uint32_t, eNotifyAction, uint32_t *, BaseType_t *);
#define xTaskNotifyAndQueryIndexed(t, i, v, a, prev) xTaskNotifyAndQueryIndexedFromISR(t, i, v, a, prev, NULL)
#define xTaskNotifyAndQuery(t, v, a, prev) xTaskNotifyAndQueryIndexed(t, 0, v, a, prev)
#define xTaskNotifyAndQueryFromISR(t, v, a, prev, w) xTaskNotifyAndQueryIndexedFromISR(t, 0, v, a, prev, w)
#define xTaskNotifyIndexed(t, i, v, a) xTaskNotifyIndexedFromISR(t, i, v, a, NULL)
#define xTaskNotifyGiveIndexed(t, i) xTaskNotifyIndexed(t, i, 0, eIncrement)
#define vTaskNotifyGiveIndexedFromISR(t, i, w) ((void)xTaskNotifyIndexedFromISR(t, i, 0, eIncrement, w))
BaseType_t xTaskNotifyWaitIndexed(unsigned, uint32_t, uint32_t, uint32_t *, TickType_t);
uint32_t ulTaskNotifyTakeIndexed(unsigned, BaseType_t, TickType_t);
BaseType_t xTaskNotifyStateClearIndexed(TaskHandle_t, unsigned);
uint32_t ulTaskNotifyValueClearIndexed(TaskHandle_t, unsigned, uint32_t);
#define xTaskNotifyStateClear(t) xTaskNotifyStateClearIndexed(t, 0)
#define ulTaskNotifyValueClear(t, m) ulTaskNotifyValueClearIndexed(t, 0, m)
#ifdef __cplusplus
}
#endif
