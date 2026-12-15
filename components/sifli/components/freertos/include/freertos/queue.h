#pragma once
#include "FreeRTOS.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct sf_queue *QueueHandle_t;
typedef QueueHandle_t QueueSetHandle_t;
typedef void *QueueSetMemberHandle_t;
QueueHandle_t xQueueCreateStatic(unsigned length, unsigned size, uint8_t *data, StaticQueue_t *control);
QueueHandle_t xQueueCreate(unsigned length, unsigned size);
void vQueueDelete(QueueHandle_t q);
BaseType_t xQueueSend(QueueHandle_t q, const void *data, TickType_t wait);
BaseType_t xQueueReceive(QueueHandle_t q, void *data, TickType_t wait);
BaseType_t xQueuePeek(QueueHandle_t q, void *data, TickType_t wait);
BaseType_t xQueuePeekFromISR(QueueHandle_t q, void *data);
BaseType_t xQueueGetStaticBuffers(QueueHandle_t q, uint8_t **data, StaticQueue_t **control);
BaseType_t xQueueSendFromISR(QueueHandle_t q, const void *data, BaseType_t *woken);
BaseType_t xQueueReceiveFromISR(QueueHandle_t q, void *data, BaseType_t *woken);
#define xQueueSendToBack xQueueSend
#define xQueueSendToBackFromISR xQueueSendFromISR
unsigned uxQueueMessagesWaiting(QueueHandle_t q);
#ifdef __cplusplus
}
#endif
#ifdef __cplusplus
extern "C" {
#endif
BaseType_t xQueueSendToFront(QueueHandle_t, const void *, TickType_t);
BaseType_t xQueueSendToFrontFromISR(QueueHandle_t, const void *, BaseType_t *);
BaseType_t xQueueOverwriteFromISR(QueueHandle_t, const void *, BaseType_t *);
#define xQueueOverwrite(q, p) xQueueOverwriteFromISR(q, p, NULL)
#define uxQueueMessagesWaitingFromISR uxQueueMessagesWaiting
#define xQueueIsQueueEmptyFromISR(q) (!uxQueueMessagesWaiting(q))
#define xQueueIsQueueFullFromISR(q) (!uxQueueSpacesAvailable(q))
UBaseType_t uxQueueSpacesAvailable(QueueHandle_t);
BaseType_t xQueueReset(QueueHandle_t);
QueueSetHandle_t xQueueCreateSet(UBaseType_t);
BaseType_t xQueueAddToSet(QueueSetMemberHandle_t, QueueSetHandle_t);
BaseType_t xQueueRemoveFromSet(QueueSetMemberHandle_t, QueueSetHandle_t);
QueueSetMemberHandle_t xQueueSelectFromSet(QueueSetHandle_t, TickType_t);
#define xQueueSelectFromSetFromISR(s) xQueueSelectFromSet(s, 0)
#ifdef __cplusplus
}
#endif
