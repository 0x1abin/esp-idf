// SPDX-License-Identifier: Apache-2.0
#include "driver/uart.h"
#include "driver/gpio.h"
#include "sifli_board.h"
#include "freertos/task.h"
#include <limits.h>
#include <rtthread.h>
#include <bf0_hal.h>
struct port {
    UART_HandleTypeDef hw;
    QueueHandle_t rx, tx, events;
    rt_mutex_t writer;
    uint64_t pins;
    bool ready;
};
static struct port ports[UART_NUM_MAX];
static IRQn_Type irq_for(int p) { return p == 1 ? USART2_IRQn : USART3_IRQn; }
static void interrupt(int p)
{
    rt_interrupt_enter();
    struct port *u = &ports[p];
    BaseType_t wake = pdFALSE;
    uart_event_t event = {.type = UART_DATA};
    if (__HAL_UART_GET_FLAG(&u->hw, UART_FLAG_ORE)) {
        __HAL_UART_CLEAR_OREFLAG(&u->hw);
        event.type = UART_FIFO_OVF;
    }
    while (__HAL_UART_GET_FLAG(&u->hw, UART_FLAG_RXNE)) {
        uint8_t byte = u->hw.Instance->RDR;
        if (xQueueSendFromISR(u->rx, &byte, &wake))
            event.size++;
        else
            event.type = UART_BUFFER_FULL;
    }
    if (u->events && (event.size || event.type != UART_DATA))
        xQueueSendFromISR(u->events, &event, &wake);
    if (u->tx && __HAL_UART_GET_FLAG(&u->hw, UART_FLAG_TXE)) {
        uint8_t byte;
        if (xQueueReceiveFromISR(u->tx, &byte, &wake))
            u->hw.Instance->TDR = byte;
        else
            __HAL_UART_DISABLE_IT(&u->hw, UART_IT_TXE);
    }
    if (wake)
        rt_schedule();
    rt_interrupt_leave();
}
void USART2_IRQHandler(void) { interrupt(1); }
void USART3_IRQHandler(void) { interrupt(2); }
bool uart_is_driver_installed(uart_port_t p) { return (unsigned)p < UART_NUM_MAX && ports[p].rx; }
esp_err_t uart_driver_install(uart_port_t p, int rx, int tx, int q, QueueHandle_t *ev, int flags)
{
    if (!p || flags)
        return ESP_ERR_NOT_SUPPORTED;
    if (p >= UART_NUM_MAX || rx <= 0 || tx < 0 || q < 0 || (ev && !q))
        return ESP_ERR_INVALID_ARG;
    struct port *u = &ports[p];
    if (u->rx)
        return ESP_ERR_INVALID_STATE;
    u->rx = xQueueCreate(rx, 1);
    u->tx = tx ? xQueueCreate(tx, 1) : NULL;
    u->events = ev ? xQueueCreate(q, sizeof(uart_event_t)) : NULL;
    u->writer = rt_mutex_create("uart", RT_IPC_FLAG_PRIO);
    if (!u->rx || (tx && !u->tx) || (ev && !u->events) || !u->writer) {
        vQueueDelete(u->rx);
        vQueueDelete(u->tx);
        vQueueDelete(u->events);
        if (u->writer)
            rt_mutex_delete(u->writer);
        *u = (struct port){0};
        return ESP_ERR_NO_MEM;
    }
    if (ev)
        *ev = u->events;
    u->hw.Instance = p == 1 ? hwp_usart2 : hwp_usart3;
    return ESP_OK;
}
esp_err_t uart_param_config(uart_port_t p, const uart_config_t *c)
{
    if (!uart_is_driver_installed(p))
        return ESP_ERR_INVALID_STATE;
    if (!c || c->baud_rate <= 0)
        return ESP_ERR_INVALID_ARG;
    if (c->flow_ctrl || c->source_clk || c->data_bits != UART_DATA_8_BITS ||
        (c->stop_bits != UART_STOP_BITS_1 && c->stop_bits != UART_STOP_BITS_2))
        return ESP_ERR_NOT_SUPPORTED;
    struct port *u = &ports[p];
    HAL_RCC_EnableModule(p == 1 ? RCC_MOD_USART2 : RCC_MOD_USART3);
    u->hw.Init.BaudRate = c->baud_rate;
    u->hw.Init.Mode = UART_MODE_TX_RX;
    u->hw.Init.StopBits = c->stop_bits == UART_STOP_BITS_1 ? UART_STOPBITS_1 : UART_STOPBITS_2;
    u->hw.Init.WordLength = c->parity ? UART_WORDLENGTH_9B : UART_WORDLENGTH_8B;
    u->hw.Init.Parity = c->parity == 2 ? UART_PARITY_EVEN : c->parity == 3 ? UART_PARITY_ODD : UART_PARITY_NONE;
    u->hw.Init.OverSampling = UART_OVERSAMPLING_16;
    if (HAL_UART_Init(&u->hw) != HAL_OK)
        return ESP_FAIL;
    u->ready = true;
    HAL_NVIC_SetPriority(irq_for(p), 5, 0);
    __HAL_UART_ENABLE_IT(&u->hw, UART_IT_RXNE);
    HAL_NVIC_EnableIRQ(irq_for(p));
    return ESP_OK;
}
esp_err_t uart_set_pin(uart_port_t p, int tx, int rx, int rts, int cts)
{
    if (!uart_is_driver_installed(p) || ports[p].pins)
        return ESP_ERR_INVALID_STATE;
    if (rts != -1 || cts != -1)
        return ESP_ERR_NOT_SUPPORTED;
    if (!GPIO_IS_VALID_GPIO(tx) || !GPIO_IS_VALID_GPIO(rx) || tx == rx)
        return ESP_ERR_INVALID_ARG;
    uint64_t mask = (1ULL << tx) | (1ULL << rx);
    if (sifli_pins_claim(mask))
        return ESP_ERR_INVALID_STATE;
    if (HAL_PIN_Set(PAD_PA00 + tx, p == 1 ? USART2_TXD : USART3_TXD, PIN_PULLUP, 1) ||
        HAL_PIN_Set(PAD_PA00 + rx, p == 1 ? USART2_RXD : USART3_RXD, PIN_PULLUP, 1)) {
        sifli_pins_release(mask);
        return ESP_ERR_NOT_SUPPORTED;
    }
    ports[p].pins = mask;
    return ESP_OK;
}
int uart_write_bytes(uart_port_t p, const void *buf, size_t n)
{
    if (!uart_is_driver_installed(p) || !ports[p].ready || !buf || n > INT_MAX)
        return -1;
    struct port *u = &ports[p];
    rt_mutex_take(u->writer, RT_WAITING_FOREVER);
    size_t written = 0;
    while (written < n) {
        uint8_t *data = (uint8_t *)buf + written;
        if (u->tx) {
            if (!xQueueSend(u->tx, data, portMAX_DELAY))
                break;
            __HAL_UART_ENABLE_IT(&u->hw, UART_IT_TXE);
            written++;
        } else {
            uint16_t part = n - written > 65535 ? 65535 : n - written;
            if (HAL_UART_Transmit(&u->hw, data, part, HAL_MAX_DELAY) != HAL_OK)
                break;
            written += part;
        }
    }
    rt_mutex_release(u->writer);
    return written;
}
int uart_read_bytes(uart_port_t p, void *buf, uint32_t n, TickType_t wait)
{
    if (!uart_is_driver_installed(p) || !ports[p].ready || !buf)
        return -1;
    uint32_t i = 0;
    while (i < n && xQueueReceive(ports[p].rx, (uint8_t *)buf + i, i ? 0 : wait))
        i++;
    return i;
}
esp_err_t uart_wait_tx_done(uart_port_t p, TickType_t wait)
{
    if (!uart_is_driver_installed(p) || !ports[p].ready)
        return ESP_ERR_INVALID_STATE;
    struct port *u = &ports[p];
    TickType_t start = rt_tick_get();
    while ((u->tx && uxQueueMessagesWaiting(u->tx)) || !__HAL_UART_GET_FLAG(&u->hw, UART_FLAG_TC)) {
        if (rt_tick_get() - start >= wait)
            return ESP_ERR_TIMEOUT;
        rt_thread_delay(1);
    }
    return ESP_OK;
}
esp_err_t uart_get_buffered_data_len(uart_port_t p, size_t *n)
{
    if (!uart_is_driver_installed(p) || !n)
        return ESP_ERR_INVALID_ARG;
    *n = uxQueueMessagesWaiting(ports[p].rx);
    return ESP_OK;
}
esp_err_t uart_flush_input(uart_port_t p)
{
    if (!uart_is_driver_installed(p))
        return ESP_ERR_INVALID_STATE;
    return xQueueReset(ports[p].rx) ? ESP_OK : ESP_FAIL;
}
esp_err_t uart_driver_delete(uart_port_t p)
{
    if (!uart_is_driver_installed(p))
        return ESP_ERR_INVALID_STATE;
    struct port *u = &ports[p];
    HAL_NVIC_DisableIRQ(irq_for(p));
    if (u->ready)
        HAL_UART_DeInit(&u->hw);
    vQueueDelete(u->rx);
    vQueueDelete(u->tx);
    vQueueDelete(u->events);
    rt_mutex_delete(u->writer);
    sifli_pins_release(u->pins);
    *u = (struct port){0};
    return ESP_OK;
}
