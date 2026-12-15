// SPDX-License-Identifier: Apache-2.0
#include "sifli_board.h"
#include "freertos/task.h"
#include "freertos/list.h"
#include "freertos/message_buffer.h"
#include "freertos/event_groups.h"
#include <rtthread.h>
#include <string.h>

int masked;
rt_tick_t now;
static sifli_board_t board;
const sifli_board_t *sifli_board(void) { return &board; }
static bool off(void) { abort(); }
static void power(bool enabled) { abort(); }
static void connect_bus(void) { abort(); }

static void wiring(void)
{
    assert(!sifli_wifi_slot());
    sifli_slot_t slot = {.pins = 0x3ff00, .bus_connect = connect_bus, .off = off};
    board.wifi = &slot;
    assert(!sifli_wifi_slot());
    slot.supply = power;
#if AIC8800_RTOS_WIRELESS_PWR_GPIO == 9
    assert(sifli_wifi_slot() == &slot);
    slot.pins &= ~(1ULL << 9);
#endif
    assert(!sifli_wifi_slot());
    board.reserved = 4;
    assert(sifli_pins_claim(4) == ESP_ERR_INVALID_STATE);
    const uint64_t tf = 0xffULL << 45, spi = 15ULL << 46;
    assert(sifli_pins_claim(tf) == ESP_OK);
    assert(sifli_pins_claim(spi) == ESP_ERR_INVALID_STATE);
    sifli_pins_release(tf);
    assert(sifli_pins_claim(spi) == ESP_OK);
    assert(sifli_pins_claim(tf) == ESP_ERR_INVALID_STATE);
    sifli_pins_release(spi);
}
static void queues(void)
{
    uint8_t buf[8] = {0xab, 0, 0, 0, 0, 0, 0, 0xcd};
    StaticQueue_t storage;
    assert(!xQueueCreate(0, 3));
    assert(!xQueueCreate(UINT32_MAX, 2));
    assert(!xQueueCreateStatic(2, 3, NULL, &storage));
    QueueHandle_t q = xQueueCreateStatic(2, 3, buf + 1, &storage);
    char result[3];
    uint8_t *data;
    StaticQueue_t *control_addr;
    assert(xQueueGetStaticBuffers(q, &data, &control_addr) && data == buf + 1 && control_addr == &storage);
    assert(!xQueuePeekFromISR(q, result) && !xQueueSend(q, NULL, 0));
    assert(q && xQueueSend(q, "abc", 0));
    assert(xQueueSendToFrontFromISR(q, "def", NULL));
    assert(!uxQueueSpacesAvailable(q) && !xQueueSend(q, "xyz", 0));
    assert(xQueuePeek(q, result, 0) && !memcmp(result, "def", 3));
    assert(xQueuePeekFromISR(q, result) && !memcmp(result, "def", 3) && uxQueueMessagesWaiting(q) == 2);
    assert(xQueueReceive(q, result, 0) && !memcmp(result, "def", 3));
    assert(xQueueReset(q) && !xQueueReceive(q, result, 0));
    assert(buf[0] == 0xab && buf[7] == 0xcd);
    vQueueDelete(q);
    q = xQueueCreate(1, 3);
    assert(!xQueueGetStaticBuffers(q, &data, &control_addr));
    QueueSetHandle_t set = xQueueCreateSet(2);
    StaticSemaphore_t control;
    SemaphoreHandle_t sem = xSemaphoreCreateBinaryStatic(&control);
    StaticSemaphore_t *sem_addr;
    assert(xSemaphoreGetStaticBuffer(sem, &sem_addr) && sem_addr == &control);
    assert(!xSemaphoreGetMutexHolderFromISR(sem));
    assert(xQueueAddToSet(q, set) && xQueueAddToSet(sem, set));
    assert(xQueueOverwrite(q, "abc") && xQueueOverwrite(q, "def"));
    assert(xSemaphoreGiveFromISR(sem, NULL));
    assert(uxSemaphoreGetCountFromISR(sem) == 1);
    assert(xQueueSelectFromSet(set, 0) == q && xQueueReceive(q, result, 0) && !memcmp(result, "def", 3));
    assert(xQueueSelectFromSet(set, 0) == sem && xSemaphoreTake(sem, 0));
    assert(!xQueueSelectFromSet(set, 0));
    assert(xQueueRemoveFromSet(q, set) && xQueueRemoveFromSet(sem, set));
    vSemaphoreDelete(sem);
    vQueueDelete(q);
    vQueueDelete(set);
    set = xQueueCreateSet(1);
    q = xQueueCreate(2, 3);
    assert(xQueueAddToSet(q, set) && xQueueSend(q, "abc", 0));
    assert(!xQueueSend(q, "def", 0) && uxQueueMessagesWaiting(q) == 1);
    assert(xQueueSelectFromSet(set, 0) == q && xQueueReceive(q, result, 0));
    assert(!memcmp(result, "abc", 3) && xQueueRemoveFromSet(q, set));
    vQueueDelete(q);
    vQueueDelete(set);
}
static void buffers(void)
{
    StaticStreamBuffer_t control;
    uint8_t data[17], out[18];
    StreamBufferHandle_t s = xStreamBufferCreateStatic(sizeof data, 0, data, &control);
    assert(xStreamBufferSend(s, "abcd", 4, 0) == 4);
    assert(xStreamBufferReceiveFromISR(s, out, 3, NULL) == 3);
    assert(xStreamBufferSend(s, "12345678901234567", 17, 0) == 16);
    assert(xStreamBufferReceive(s, out, 18, 0) == 17 && !memcmp(out, "d1234567890123456", 17));
    vStreamBufferDelete(s);
    MessageBufferHandle_t m = xMessageBufferCreate(17);
    for (unsigned i = 0; i < 18; i++) {
        assert(xMessageBufferSend(m, "hello", 5, 0) == 5);
        assert(!xMessageBufferReceive(m, out, 4, 0));
        assert(xMessageBufferNextMessageLengthBytes(m) == 5);
        assert(xMessageBufferReceive(m, out, sizeof out, 0) == 5 && !memcmp(out, "hello", 5));
    }
    vMessageBufferDelete(m);
}

int main(void)
{
    wiring();
    queues();
    buffers();
    TimeOut_t last = UINT32_MAX - 1;
    TickType_t wait = 5;
    now = 2;
    assert(!xTaskCheckForTimeOut(&last, &wait) && wait == 1);
    now++;
    assert(xTaskCheckForTimeOut(&last, &wait));
    vTaskSetTimeOutState(&last);
    wait = portMAX_DELAY;
    ++now;
    assert(!xTaskCheckForTimeOut(&last, &wait) && wait == portMAX_DELAY);
    StaticEventGroup_t storage;
    EventGroupHandle_t g = xEventGroupCreateStatic(&storage);
    assert(xEventGroupSync(g, 1, 3, 0) == 1);
    assert(xEventGroupSync(g, 2, 3, 0) == 3 && !xEventGroupGetBits(g));
    assert(xEventGroupSetBitsFromISR(g, 7, NULL));
    assert(xEventGroupWaitBits(g, 5, pdTRUE, pdTRUE, 0) == 7 && xEventGroupGetBits(g) == 2);
    vEventGroupDelete(g);
    assert(!masked);
}
