#pragma once
#include "FreeRTOS.h"
typedef StaticList_t List_t;
typedef TickType_t TimeOut_t;
#define listLIST_IS_EMPTY(l) ((l)->next == (l))
#ifdef __cplusplus
extern "C" {
#endif
void vListInitialise(List_t *list);
void vTaskInternalSetTimeOutState(TimeOut_t *time);
BaseType_t xTaskCheckForTimeOut(TimeOut_t *time, TickType_t *wait);
void vTaskPlaceOnEventList(List_t *list, TickType_t wait);
BaseType_t xTaskRemoveFromEventList(List_t *list);
#ifdef __cplusplus
}
#endif
