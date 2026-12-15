// SPDX-License-Identifier: Apache-2.0
#include "driver/spi_master.h"
#include <rtthread.h>
#include <bf0_hal.h>
#include <stdlib.h>
#include "sifli_board.h"
#include "freertos/task.h"
struct result {
    spi_transaction_t *transaction;
    esp_err_t error;
};
static void process(void *arg);
#undef GPIO_MODE_OUTPUT

struct sf_spi_device {
    int cs;
    SPI_InitTypeDef init;
    spi_device_interface_config_t cfg;
    QueueHandle_t pending, done;
    SemaphoreHandle_t space;
    unsigned queued;
    rt_thread_t owner;
};
static SPI_HandleTypeDef hw;
static rt_mutex_t lock;
static spi_bus_config_t pins;
static unsigned devices;
static uint64_t mask(const spi_bus_config_t *c)
{
    return (1ULL << c->sclk_io_num) | (c->mosi_io_num < 0 ? 0 : 1ULL << c->mosi_io_num) |
           (c->miso_io_num < 0 ? 0 : 1ULL << c->miso_io_num);
}

esp_err_t spi_bus_initialize(spi_host_device_t host, const spi_bus_config_t *c, spi_dma_chan_t dma)
{
    if (host != SPI2_HOST || dma != SPI_DMA_DISABLED)
        return ESP_ERR_NOT_SUPPORTED;
    if (!c || !GPIO_IS_VALID_GPIO(c->sclk_io_num) || c->max_transfer_sz < 0 ||
        (c->mosi_io_num != -1 && !GPIO_IS_VALID_GPIO(c->mosi_io_num)) ||
        (c->miso_io_num != -1 && !GPIO_IS_VALID_GPIO(c->miso_io_num)) || c->sclk_io_num == c->mosi_io_num ||
        c->sclk_io_num == c->miso_io_num || c->mosi_io_num == c->miso_io_num)
        return ESP_ERR_INVALID_ARG;
    if (c->intr_flags || c->flags)
        return ESP_ERR_NOT_SUPPORTED;
    if (lock || sifli_pins_claim(mask(c)))
        return ESP_ERR_INVALID_STATE;
    lock = rt_mutex_create("spi1", RT_IPC_FLAG_PRIO);
    if (!lock) {
        sifli_pins_release(mask(c));
        return ESP_ERR_NO_MEM;
    }
    HAL_RCC_EnableModule(RCC_MOD_SPI1);
    hw.Instance = hwp_spi1;
    hw.core = CORE_ID_HCPU;
    if (HAL_PIN_Set(PAD_PA00 + c->sclk_io_num, SPI1_MATRIX_CLK, PIN_NOPULL, 1) ||
        (c->mosi_io_num >= 0 && HAL_PIN_Set(PAD_PA00 + c->mosi_io_num, SPI1_MATRIX_DIO, PIN_NOPULL, 1)) ||
        (c->miso_io_num >= 0 && HAL_PIN_Set(PAD_PA00 + c->miso_io_num, SPI1_MATRIX_DI, PIN_NOPULL, 1))) {
        rt_mutex_delete(lock);
        sifli_pins_release(mask(c));
        lock = NULL;
        return ESP_FAIL;
    }
    pins = *c;
    return ESP_OK;
}
esp_err_t spi_bus_free(spi_host_device_t host)
{
    if (host != SPI2_HOST || !lock || devices)
        return ESP_ERR_INVALID_STATE;
    if (hw.State != HAL_SPI_STATE_RESET && HAL_SPI_DeInit(&hw) != HAL_OK)
        return ESP_FAIL;
    rt_mutex_delete(lock);
    sifli_pins_release(mask(&pins));
    lock = NULL;
    return ESP_OK;
}
esp_err_t spi_bus_add_device(spi_host_device_t host, const spi_device_interface_config_t *cfg, spi_device_handle_t *out)
{
    if (host != SPI2_HOST || !lock)
        return ESP_ERR_INVALID_STATE;
    if (!cfg || !out || cfg->mode > 3 || cfg->clock_speed_hz <= 0)
        return ESP_ERR_INVALID_ARG;
    if (cfg->command_bits > 16 || cfg->address_bits > 64 || cfg->dummy_bits > 64 ||
        ((cfg->command_bits | cfg->address_bits | cfg->dummy_bits) & 7) || cfg->flags || cfg->queue_size < 0)
        return ESP_ERR_NOT_SUPPORTED;
    uint32_t div = (48000000U + cfg->clock_speed_hz - 1) / cfg->clock_speed_hz;
    if (div > SPI_BAUDRATE_PRESCALER_MAX || cfg->clock_speed_hz > 48000000)
        return ESP_ERR_NOT_SUPPORTED;
    int cs = cfg->spics_io_num;
    if (cs != -1 &&
        (!GPIO_IS_VALID_GPIO(cs) || cs == pins.mosi_io_num || cs == pins.miso_io_num || cs == pins.sclk_io_num))
        return ESP_ERR_INVALID_ARG;
    spi_device_handle_t d = calloc(1, sizeof(*d));
    if (!d)
        return ESP_ERR_NO_MEM;
    d->cs = cs;
    if (cs >= 0 && (gpio_set_direction(cs, GPIO_MODE_OUTPUT) != ESP_OK || gpio_set_level(cs, 1) != ESP_OK)) {
        free(d);
        return ESP_FAIL;
    }
    d->init.Mode = SPI_MODE_MASTER;
    d->init.Direction = SPI_DIRECTION_2LINES;
    d->init.DataSize = SPI_DATASIZE_8BIT;
    d->init.CLKPhase = (cfg->mode & 1) ? SPI_PHASE_2EDGE : SPI_PHASE_1EDGE;
    d->init.CLKPolarity = (cfg->mode & 2) ? SPI_POLARITY_HIGH : SPI_POLARITY_LOW;
    d->init.BaudRatePrescaler = div;
    d->init.FrameFormat = SPI_FRAME_FORMAT_SPI;
    d->init.SFRMPol = SPI_SFRMPOL_HIGH;
    d->cfg = *cfg;
    if (cfg->queue_size) {
        d->pending = xQueueCreate(cfg->queue_size, sizeof(spi_transaction_t *));
        d->done = xQueueCreate(cfg->queue_size, sizeof(struct result));
        d->space = xSemaphoreCreateCounting(cfg->queue_size, cfg->queue_size);
        if (!d->pending || !d->done || !d->space || !xTaskCreate(process, "spi", 3072, d, 12, NULL)) {
            vQueueDelete(d->pending);
            vQueueDelete(d->done);
            if (d->space)
                vSemaphoreDelete(d->space);
            if (cs >= 0)
                gpio_reset_pin(cs);
            free(d);
            return ESP_ERR_NO_MEM;
        }
    }
    __atomic_add_fetch(&devices, 1, __ATOMIC_RELAXED);
    *out = d;
    return ESP_OK;
}
esp_err_t spi_bus_remove_device(spi_device_handle_t d)
{
    if (!d)
        return ESP_ERR_INVALID_ARG;
    if (d->owner || d->queued)
        return ESP_ERR_INVALID_STATE;
    if (d->pending) {
        spi_transaction_t *end = NULL;
        struct result ack;
        xQueueSend(d->pending, &end, portMAX_DELAY);
        xQueueReceive(d->done, &ack, portMAX_DELAY);
        vQueueDelete(d->pending);
        vQueueDelete(d->done);
        vSemaphoreDelete(d->space);
    }
    if (d->cs >= 0)
        gpio_reset_pin(d->cs);
    free(d);
    __atomic_sub_fetch(&devices, 1, __ATOMIC_RELAXED);
    return ESP_OK;
}
esp_err_t spi_device_polling_transmit(spi_device_handle_t d, spi_transaction_t *t)
{
    if (!d || !t || !t->length || t->length > UINT16_MAX * 8U)
        return ESP_ERR_INVALID_ARG;
    if (t->flags & ~(SPI_TRANS_USE_TXDATA | SPI_TRANS_USE_RXDATA) || t->length % 8 ||
        (t->rxlength && t->rxlength != t->length))
        return ESP_ERR_NOT_SUPPORTED;
    size_t n = t->length / 8;
    if ((t->flags && n > 4) || (pins.max_transfer_sz && n > pins.max_transfer_sz))
        return ESP_ERR_INVALID_SIZE;
    uint8_t *tx = (t->flags & SPI_TRANS_USE_TXDATA) ? t->tx_data : (uint8_t *)t->tx_buffer;
    uint8_t *rx = (t->flags & SPI_TRANS_USE_RXDATA) ? t->rx_data : t->rx_buffer;
    if ((!tx && !rx) || (tx && pins.mosi_io_num < 0) || (rx && pins.miso_io_num < 0))
        return ESP_ERR_INVALID_ARG;
    if (rt_mutex_take(lock, RT_WAITING_FOREVER) != RT_EOK)
        return ESP_FAIL;
    hw.Init = d->init;
    HAL_StatusTypeDef status = HAL_SPI_Init(&hw);
    if (status == HAL_OK) {
        if (d->cs >= 0)
            gpio_set_level(d->cs, 0);
        uint32_t ms = 100 + (n * d->init.BaudRatePrescaler) / 6000;
        uint8_t header[18] = {0};
        unsigned offset = 0;
        for (int shift = d->cfg.command_bits - 8; shift >= 0; shift -= 8)
            header[offset++] = t->cmd >> shift;
        for (int shift = d->cfg.address_bits - 8; shift >= 0; shift -= 8)
            header[offset++] = t->addr >> shift;
        offset += d->cfg.dummy_bits / 8;
        if (d->cfg.pre_cb)
            d->cfg.pre_cb(t);
        if (offset)
            status = HAL_SPI_Transmit(&hw, header, offset, ms);
        if (status == HAL_OK) {
            if (tx && rx)
                status = HAL_SPI_TransmitReceive(&hw, tx, rx, n, ms);
            else if (tx)
                status = HAL_SPI_Transmit(&hw, tx, n, ms);
            else
                status = HAL_SPI_Receive(&hw, rx, n, ms);
        }
        if (d->cs >= 0)
            gpio_set_level(d->cs, 1);
        if (d->cfg.post_cb)
            d->cfg.post_cb(t);
    }
    rt_mutex_release(lock);
    return status == HAL_OK ? ESP_OK : status == HAL_TIMEOUT ? ESP_ERR_TIMEOUT : ESP_FAIL;
}
esp_err_t spi_device_transmit(spi_device_handle_t d, spi_transaction_t *t) { return spi_device_polling_transmit(d, t); }
static void process(void *arg)
{
    spi_device_handle_t d = arg;
    for (;;) {
        spi_transaction_t *t = NULL;
        if (!xQueueReceive(d->pending, &t, portMAX_DELAY))
            continue;
        struct result result = {t, t ? spi_device_polling_transmit(d, t) : ESP_OK};
        xQueueSend(d->done, &result, portMAX_DELAY);
        if (!t)
            break;
    }
    vTaskDelete(NULL);
}
esp_err_t spi_device_acquire_bus(spi_device_handle_t d, TickType_t wait)
{
    if (!d || d->queued || d->owner)
        return ESP_ERR_INVALID_STATE;
    if (rt_mutex_take(lock, wait))
        return ESP_ERR_TIMEOUT;
    d->owner = rt_thread_self();
    return ESP_OK;
}
void spi_device_release_bus(spi_device_handle_t d)
{
    if (d && d->owner == rt_thread_self()) {
        d->owner = NULL;
        rt_mutex_release(lock);
    }
}
esp_err_t spi_device_queue_trans(spi_device_handle_t d, spi_transaction_t *t, TickType_t wait)
{
    if (!d || !t || !d->pending)
        return ESP_ERR_INVALID_ARG;
    if (d->owner)
        return ESP_ERR_INVALID_STATE;
    if (!xSemaphoreTake(d->space, wait))
        return ESP_ERR_TIMEOUT;
    __atomic_add_fetch(&d->queued, 1, __ATOMIC_RELAXED);
    if (!xQueueSend(d->pending, &t, 0)) {
        __atomic_sub_fetch(&d->queued, 1, __ATOMIC_RELAXED);
        xSemaphoreGive(d->space);
        return ESP_FAIL;
    }
    return ESP_OK;
}
esp_err_t spi_device_get_trans_result(spi_device_handle_t d, spi_transaction_t **t, TickType_t wait)
{
    if (!d || !t || !d->done)
        return ESP_ERR_INVALID_ARG;
    struct result result;
    if (!xQueueReceive(d->done, &result, wait))
        return ESP_ERR_TIMEOUT;
    *t = result.transaction;
    __atomic_sub_fetch(&d->queued, 1, __ATOMIC_RELAXED);
    xSemaphoreGive(d->space);
    return result.error;
}
