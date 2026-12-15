// SPDX-License-Identifier: Apache-2.0
#include "driver/i2c_master.h"
#include <stdlib.h>
#include "sifli_board.h"
#include <rtthread.h>
#include <bf0_hal.h>

struct sf_bus {
    I2C_HandleTypeDef hw;
    rt_mutex_t lock;
    int port, scl, sda, pull;
    unsigned devices;
};
struct sf_device {
    i2c_master_bus_handle_t bus;
    uint16_t address;
    uint32_t hz;
};
static bool busy[2];

static esp_err_t speed(i2c_master_bus_handle_t b, uint32_t hz)
{
    if (b->hw.Init.ClockSpeed == hz)
        return ESP_OK;
    b->hw.Init.ClockSpeed = hz;
    b->hw.Mode = HAL_I2C_MODE_MASTER;
    if (HAL_I2C_Init(&b->hw) == HAL_OK) {
        // The SDK leaves IUE cleared for masters until the bus is claimed.
        __HAL_I2C_ENABLE(&b->hw);
        return ESP_OK;
    }
    b->hw.Init.ClockSpeed = 0;
    return ESP_FAIL;
}
esp_err_t i2c_new_master_bus(const i2c_master_bus_config_t *cfg, i2c_master_bus_handle_t *out)
{
    if (!cfg || !out || cfg->i2c_port < -1 || cfg->i2c_port > 1 || !GPIO_IS_VALID_GPIO(cfg->sda_io_num) ||
        !GPIO_IS_VALID_GPIO(cfg->scl_io_num) || cfg->sda_io_num == cfg->scl_io_num)
        return ESP_ERR_INVALID_ARG;
    if (cfg->trans_queue_depth || cfg->intr_priority || cfg->flags.allow_pd || cfg->clk_source)
        return ESP_ERR_NOT_SUPPORTED;
    int p = cfg->i2c_port;
    if (p < 0)
        p = __atomic_load_n(&busy[0], __ATOMIC_ACQUIRE) ? 1 : 0;
    if (__atomic_test_and_set(&busy[p], __ATOMIC_ACQUIRE))
        return ESP_ERR_INVALID_STATE;
    i2c_master_bus_handle_t b = calloc(1, sizeof(*b));
    if (!b || !(b->lock = rt_mutex_create("i2c", RT_IPC_FLAG_PRIO))) {
        free(b);
        __atomic_clear(&busy[p], __ATOMIC_RELEASE);
        return ESP_ERR_NO_MEM;
    }
    if (sifli_pins_claim((1ULL << cfg->scl_io_num) | (1ULL << cfg->sda_io_num))) {
        rt_mutex_delete(b->lock);
        free(b);
        __atomic_clear(&busy[p], __ATOMIC_RELEASE);
        return ESP_ERR_INVALID_STATE;
    }
    b->port = p;
    b->scl = cfg->scl_io_num;
    b->sda = cfg->sda_io_num;
    HAL_RCC_EnableModule(p ? RCC_MOD_I2C2 : RCC_MOD_I2C1);
    b->hw.Instance = p ? hwp_i2c2 : hwp_i2c1;
    b->hw.core = CORE_ID_HCPU;
    b->hw.Init.AddressingMode = I2C_ADDRESSINGMODE_7BIT;
    b->hw.Init.GeneralCallMode = I2C_GENERALCALL_DISABLE;
    b->hw.dnf = cfg->glitch_ignore_cnt;
    int pull = cfg->flags.enable_internal_pullup ? PIN_PULLUP : PIN_NOPULL;
    b->pull = pull;
    if (HAL_PIN_Set(PAD_PA00 + b->scl, p ? I2C2_SCL : I2C1_SCL, pull, 1) ||
        HAL_PIN_Set(PAD_PA00 + b->sda, p ? I2C2_SDA : I2C1_SDA, pull, 1) || speed(b, 100000) != ESP_OK) {
        sifli_pins_release((1ULL << b->scl) | (1ULL << b->sda));
        rt_mutex_delete(b->lock);
        free(b);
        __atomic_clear(&busy[p], __ATOMIC_RELEASE);
        return ESP_FAIL;
    }
    *out = b;
    return ESP_OK;
}
esp_err_t i2c_del_master_bus(i2c_master_bus_handle_t b)
{
    if (!b)
        return ESP_ERR_INVALID_ARG;
    if (b->devices)
        return ESP_ERR_INVALID_STATE;
    if (HAL_I2C_DeInit(&b->hw) != HAL_OK)
        return ESP_FAIL;
    sifli_pins_release((1ULL << b->scl) | (1ULL << b->sda));
    rt_mutex_delete(b->lock);
    __atomic_clear(&busy[b->port], __ATOMIC_RELEASE);
    free(b);
    return ESP_OK;
}
esp_err_t i2c_master_bus_add_device(i2c_master_bus_handle_t b, const i2c_device_config_t *c,
                                    i2c_master_dev_handle_t *out)
{
    if (!b || !c || !out || c->device_address > 127 || !c->scl_speed_hz)
        return ESP_ERR_INVALID_ARG;
    if (c->dev_addr_length != I2C_ADDR_BIT_LEN_7 || c->scl_speed_hz < 100000 || c->scl_speed_hz > 400000 ||
        c->scl_wait_us || c->flags.disable_ack_check)
        return ESP_ERR_NOT_SUPPORTED;
    i2c_master_dev_handle_t d = malloc(sizeof(*d));
    if (!d)
        return ESP_ERR_NO_MEM;
    *d = (struct sf_device){b, c->device_address, c->scl_speed_hz};
    __atomic_add_fetch(&b->devices, 1, __ATOMIC_RELAXED);
    *out = d;
    return ESP_OK;
}
esp_err_t i2c_master_bus_rm_device(i2c_master_dev_handle_t d)
{
    if (!d)
        return ESP_ERR_INVALID_ARG;
    __atomic_sub_fetch(&d->bus->devices, 1, __ATOMIC_RELAXED);
    free(d);
    return ESP_OK;
}

// SF32LB57 rejects START and STOP on the same transfer. For the address-only
// probe temporarily release the hardware bus and clock the address on GPIO.
// Never drive either line high, and never send a data byte to the slave.
static void line(int pin, bool release)
{
    GPIO_InitTypeDef io = {.Pin = pin, .Mode = release ? GPIO_MODE_INPUT : GPIO_MODE_OUTPUT_OD, .Pull = GPIO_NOPULL};
    HAL_GPIO_Init(hwp_gpio1, &io);
    if (!release)
        HAL_GPIO_WritePin(hwp_gpio1, pin, GPIO_PIN_RESET);
    HAL_Delay_us(5);
}

static bool clock_high(int pin, uint32_t start, uint32_t timeout)
{
    line(pin, true);
    while (!HAL_GPIO_ReadPin(hwp_gpio1, pin)) {
        if (HAL_GetTick() - start >= timeout)
            return false;
    }
    return true;
}

esp_err_t i2c_master_probe(i2c_master_bus_handle_t b, uint16_t addr, int ms)
{
    if (!b || addr > 127 || ms < -1)
        return ESP_ERR_INVALID_ARG;
    if (rt_mutex_take(b->lock, ms) != RT_EOK)
        return ESP_ERR_TIMEOUT;
    int clk = b->scl, data = b->sda;
    esp_err_t result = ESP_ERR_TIMEOUT;
    uint32_t start = HAL_GetTick();
    __HAL_I2C_DISABLE(&b->hw);
    line(clk, true);
    line(data, true);
    HAL_GPIO_WritePin(hwp_gpio1, clk, GPIO_PIN_RESET);
    HAL_GPIO_WritePin(hwp_gpio1, data, GPIO_PIN_RESET);
    HAL_PIN_Set(PAD_PA00 + clk, GPIO_A0 + clk, b->pull, 1);
    HAL_PIN_Set(PAD_PA00 + data, GPIO_A0 + data, b->pull, 1);
    if (!clock_high(clk, start, ms) || !HAL_GPIO_ReadPin(hwp_gpio1, data))
        goto restore;
    line(data, false);
    for (int i = 7; i >= 0; --i) {
        line(clk, false);
        line(data, ((addr << 1) & (1U << i)) != 0);
        if (!clock_high(clk, start, ms))
            goto restore;
    }
    line(clk, false);
    line(data, true);
    if (!clock_high(clk, start, ms))
        goto restore;
    result = HAL_GPIO_ReadPin(hwp_gpio1, data) ? ESP_ERR_NOT_FOUND : ESP_OK;
    line(clk, false);
    line(data, false);
    if (!clock_high(clk, start, ms))
        result = ESP_ERR_TIMEOUT;
restore:
    line(data, true);
    line(clk, true);
    HAL_PIN_Set(PAD_PA00 + clk, b->port ? I2C2_SCL : I2C1_SCL, b->pull, 1);
    HAL_PIN_Set(PAD_PA00 + data, b->port ? I2C2_SDA : I2C1_SDA, b->pull, 1);
    __HAL_I2C_ENABLE(&b->hw);
    rt_mutex_release(b->lock);
    return result;
}

// The HAL memory API accepts at most two address bytes. Use the same
// open-drain path as probe for longer prefixes and repeated START.
static esp_err_t software(i2c_master_bus_handle_t b, int addr, const uint8_t *tx, size_t n, uint8_t *rx, size_t m,
                          int ms)
{
    int clk = b->scl, data = b->sda;
    uint32_t start = HAL_GetTick();
    esp_err_t rc = ESP_ERR_TIMEOUT;
    __HAL_I2C_DISABLE(&b->hw);
    line(data, true);
    line(clk, true);
    HAL_PIN_Set(PAD_PA00 + clk, GPIO_A0 + clk, b->pull, 1);
    HAL_PIN_Set(PAD_PA00 + data, GPIO_A0 + data, b->pull, 1);
    if (addr < 0) {
        for (int i = 0; i < 9 && !HAL_GPIO_ReadPin(hwp_gpio1, data); i++) {
            line(clk, false);
            if (!clock_high(clk, start, ms))
                goto cleanup;
        }
        rc = ESP_OK;
        goto stop;
    }
    for (int read = 0; read < 2; read++) {
        line(data, true);
        if (!clock_high(clk, start, ms) || !HAL_GPIO_ReadPin(hwp_gpio1, data))
            goto cleanup;
        line(data, false);
        line(clk, false);
        for (size_t i = 0; i <= (read ? m : n); i++) {
            if (ms >= 0 && HAL_GetTick() - start >= (uint32_t)ms)
                goto stop;
            bool input = read && i;
            uint8_t v = i ? (input ? 0 : tx[i - 1]) : ((addr << 1) | read);
            for (int bit = 7; bit >= 0; bit--) {
                line(data, input || (v & (1u << bit)));
                if (!clock_high(clk, start, ms))
                    goto cleanup;
                if (input && HAL_GPIO_ReadPin(hwp_gpio1, data))
                    v |= 1u << bit;
                line(clk, false);
            }
            line(data, !input || i == m);
            if (!clock_high(clk, start, ms))
                goto cleanup;
            bool nack = !input && HAL_GPIO_ReadPin(hwp_gpio1, data);
            line(clk, false);
            if (nack) {
                rc = ESP_ERR_NOT_FOUND;
                goto stop;
            }
            if (input)
                rx[i - 1] = v;
        }
    }
    rc = ESP_OK;
stop:
    line(clk, false);
    line(data, false);
    if (!clock_high(clk, start, ms))
        rc = ESP_ERR_TIMEOUT;
    line(data, true);
    if (!HAL_GPIO_ReadPin(hwp_gpio1, data))
        rc = ESP_ERR_TIMEOUT;
cleanup:
    line(data, true);
    line(clk, true);
    HAL_PIN_Set(PAD_PA00 + clk, b->port ? I2C2_SCL : I2C1_SCL, b->pull, 1);
    HAL_PIN_Set(PAD_PA00 + data, b->port ? I2C2_SDA : I2C1_SDA, b->pull, 1);
    __HAL_I2C_ENABLE(&b->hw);
    return rc;
}
esp_err_t i2c_master_bus_reset(i2c_master_bus_handle_t b)
{
    if (!b)
        return ESP_ERR_INVALID_ARG;
    if (rt_mutex_take(b->lock, 100))
        return ESP_ERR_TIMEOUT;
    uint32_t hz = b->hw.Init.ClockSpeed;
    HAL_I2C_DeInit(&b->hw);
    b->hw.Init.ClockSpeed = 0;
    esp_err_t rc = software(b, -1, NULL, 0, NULL, 0, 100);
    if (speed(b, hz))
        rc = ESP_FAIL;
    rt_mutex_release(b->lock);
    return rc;
}
static esp_err_t transfer(i2c_master_dev_handle_t d, const uint8_t *tx, size_t n, uint8_t *rx, size_t m, int ms)
{
    if (!d || ms < -1 || n == SIZE_MAX || m == SIZE_MAX || (!(n && m) && (n > UINT16_MAX || m > UINT16_MAX)) ||
        (n && !tx) || (m && !rx))
        return ESP_ERR_INVALID_ARG;
    i2c_master_bus_handle_t b = d->bus;
    if (rt_mutex_take(b->lock, ms) != RT_EOK)
        return ESP_ERR_TIMEOUT;
    esp_err_t err = speed(b, d->hz);
    if (!err && m && (n > 2 || m > UINT16_MAX))
        err = software(b, d->address, tx, n, rx, m, ms);
    else if (!err) {
        HAL_StatusTypeDef status;
        if (!n)
            status = HAL_I2C_Master_Receive(&b->hw, d->address, rx, m, ms);
        else if (!m)
            status = HAL_I2C_Master_Transmit(&b->hw, d->address, (uint8_t *)tx, n, ms);
        else
            status = HAL_I2C_Mem_Read(&b->hw, d->address, n == 1 ? tx[0] : (tx[0] << 8) | tx[1],
                                      n == 1 ? I2C_MEMADD_SIZE_8BIT : I2C_MEMADD_SIZE_16BIT, rx, m, ms);
        if (status != HAL_OK)
            err = status == HAL_TIMEOUT || status == HAL_BUSY ? ESP_ERR_TIMEOUT : ESP_FAIL;
    }
    if (err == ESP_ERR_TIMEOUT)
        i2c_master_bus_reset(b);
    rt_mutex_release(b->lock);
    return err;
}
esp_err_t i2c_master_transmit(i2c_master_dev_handle_t d, const uint8_t *data, size_t n, int ms)
{
    return n ? transfer(d, data, n, NULL, 0, ms) : ESP_ERR_INVALID_ARG;
}
esp_err_t i2c_master_receive(i2c_master_dev_handle_t d, uint8_t *data, size_t n, int ms)
{
    return n ? transfer(d, NULL, 0, data, n, ms) : ESP_ERR_INVALID_ARG;
}
esp_err_t i2c_master_transmit_receive(i2c_master_dev_handle_t d, const uint8_t *tx, size_t n, uint8_t *rx, size_t m,
                                      int ms)
{
    return n && m ? transfer(d, tx, n, rx, m, ms) : ESP_ERR_INVALID_ARG;
}
