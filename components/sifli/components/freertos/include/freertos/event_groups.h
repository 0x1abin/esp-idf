// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "FreeRTOS.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct sf_event_group *EventGroupHandle_t;
typedef uint32_t EventBits_t;
EventGroupHandle_t xEventGroupCreate(void);
void vEventGroupDelete(EventGroupHandle_t group);
EventBits_t xEventGroupWaitBits(EventGroupHandle_t, EventBits_t, BaseType_t clear, BaseType_t all, TickType_t timeout);
EventBits_t xEventGroupSetBits(EventGroupHandle_t, EventBits_t);
EventBits_t xEventGroupClearBits(EventGroupHandle_t, EventBits_t);
BaseType_t xEventGroupSetBitsFromISR(EventGroupHandle_t, EventBits_t, BaseType_t *);
#define xEventGroupGetBits(g) xEventGroupClearBits(g, 0)
#define xEventGroupGetBitsFromISR xEventGroupGetBits
#ifdef __cplusplus
}
#endif
#ifdef __cplusplus
extern "C" {
#endif
EventGroupHandle_t xEventGroupCreateStatic(StaticEventGroup_t *);
EventBits_t xEventGroupSync(EventGroupHandle_t, EventBits_t, EventBits_t, TickType_t);
#ifdef __cplusplus
}
#endif
