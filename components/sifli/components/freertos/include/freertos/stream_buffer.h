// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "esp_err.h"
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "FreeRTOS.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct sf_stream *StreamBufferHandle_t;
StreamBufferHandle_t sf_stream_new(size_t, size_t, bool, uint8_t *, StaticStreamBuffer_t *);
#define xStreamBufferCreate(n, t) sf_stream_new(n, t, false, NULL, NULL)
#define xStreamBufferCreateStatic(n, t, d, b) sf_stream_new(n, t, false, d, b)
size_t xStreamBufferSend(StreamBufferHandle_t, const void *, size_t, TickType_t);
size_t xStreamBufferReceive(StreamBufferHandle_t, void *, size_t, TickType_t);
size_t xStreamBufferSendFromISR(StreamBufferHandle_t, const void *, size_t, BaseType_t *);
size_t xStreamBufferReceiveFromISR(StreamBufferHandle_t, void *, size_t, BaseType_t *);
size_t xStreamBufferBytesAvailable(StreamBufferHandle_t);
size_t xStreamBufferSpacesAvailable(StreamBufferHandle_t);
size_t xStreamBufferNextMessageLengthBytes(StreamBufferHandle_t);
BaseType_t xStreamBufferReset(StreamBufferHandle_t);
BaseType_t xStreamBufferSetTriggerLevel(StreamBufferHandle_t, size_t);
#define xStreamBufferIsEmpty(s) (!xStreamBufferBytesAvailable(s))
#define xStreamBufferIsFull(s) (!xStreamBufferSpacesAvailable(s))
void vStreamBufferDelete(StreamBufferHandle_t);
#ifdef __cplusplus
}
#endif
