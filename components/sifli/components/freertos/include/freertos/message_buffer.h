// SPDX-License-Identifier: Apache-2.0
#pragma once
#include "stream_buffer.h"
typedef StreamBufferHandle_t MessageBufferHandle_t;
#define xMessageBufferCreate(n) sf_stream_new(n, 1, true, NULL, NULL)
#define xMessageBufferCreateStatic(n, d, b) sf_stream_new(n, 1, true, d, b)
#define xMessageBufferSend xStreamBufferSend
#define xMessageBufferReceive xStreamBufferReceive
#define xMessageBufferSendFromISR xStreamBufferSendFromISR
#define xMessageBufferReceiveFromISR xStreamBufferReceiveFromISR
#define xMessageBufferReset xStreamBufferReset
#define xMessageBufferIsEmpty xStreamBufferIsEmpty
#define xMessageBufferSpacesAvailable xStreamBufferSpacesAvailable
#define xMessageBufferNextMessageLengthBytes xStreamBufferNextMessageLengthBytes
#define xMessageBufferIsFull(s) (xStreamBufferSpacesAvailable(s) <= sizeof(size_t))
#define vMessageBufferDelete vStreamBufferDelete
