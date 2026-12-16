// SPDX-License-Identifier: Apache-2.0
#include "sdkconfig.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "freertos/timers.h"
#include "freertos/semphr.h"
#include "freertos/queue.h"
#include "freertos/ringbuf.h"
#include "freertos/stream_buffer.h"
#include "freertos/message_buffer.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"

#define CHECK(x)                                                                                                       \
    do {                                                                                                               \
        if (!(x)) {                                                                                                    \
            std::printf("FAIL line %d: %s\n", __LINE__, #x);                                                           \
            std::abort();                                                                                              \
        }                                                                                                              \
    } while (0)
static unsigned instances;
struct Counter {
    Counter() { instances++; }
    ~Counter() { instances--; }
};
static Counter global;
static SemaphoreHandle_t button;

static void check_memory()
{
    CHECK(instances == 1);
    auto aligned = heap_caps_aligned_alloc(32, 128, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    CHECK(aligned && !(reinterpret_cast<uintptr_t>(aligned) & 31));
    heap_caps_free(aligned);
    multi_heap_info_t info = {};
    heap_caps_get_info(&info, MALLOC_CAP_INTERNAL);
    CHECK(info.largest_free_block && info.largest_free_block <= info.total_free_bytes);
    {
        auto local = std::make_unique<Counter>();
        CHECK(instances == 2);
    }
    CHECK(instances == 1);
    CHECK(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) > 0);
    for (auto cap : {MALLOC_CAP_INTERNAL, MALLOC_CAP_SPIRAM}) {
        if (cap == MALLOC_CAP_SPIRAM && !heap_caps_get_free_size(cap)) {
#ifdef CONFIG_IDF_TARGET_SF32LB57
            CHECK(false);
#endif
            continue;
        }
        auto p = static_cast<uint8_t *>(heap_caps_calloc(32, 1, cap | MALLOC_CAP_8BIT));
        CHECK(p && !p[31]);
        p[31] = 123;
        p = static_cast<uint8_t *>(heap_caps_realloc(p, 64, cap | MALLOC_CAP_8BIT));
        CHECK(p && p[31] == 123);
        heap_caps_free(p);
    }
}

static void check_static_task()
{
    alignas(16) static StackType_t stack[3072];
    static StaticTask_t control;
    auto parent = xTaskGetCurrentTaskHandle();
    auto child = xTaskCreateStatic(
        [](void *arg) {
            CHECK(ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2000)) == 1);
            xTaskNotifyGive(static_cast<TaskHandle_t>(arg));
            vTaskDelete(nullptr);
        },
        "static_test", sizeof(stack), parent, 3, stack, &control);
    CHECK(child && xTaskGetHandle("static_test") == child);
    vTaskPrioritySet(child, 4);
    CHECK(uxTaskPriorityGet(child) == 4 && xTaskNotifyGive(child));
    CHECK(ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2000)) == 1);
#if configUSE_STATS_FORMATTING_FUNCTIONS && configGENERATE_RUN_TIME_STATS
    auto rows = std::make_unique<char[]>((uxTaskGetNumberOfTasks() + 4) * 64);
    vTaskList(rows.get());
    CHECK(std::strstr(rows.get(), pcTaskGetName(parent)));
    vTaskGetRunTimeStats(rows.get());
    CHECK(std::strstr(rows.get(), pcTaskGetName(parent)));
#endif
}

static void check_ipc()
{
    StaticSemaphore_t storage;
    auto sem = xSemaphoreCreateBinaryStatic(&storage);
    StaticSemaphore_t *sem_storage = nullptr;
    CHECK(xSemaphoreGetStaticBuffer(sem, &sem_storage) && sem_storage == &storage);
    CHECK(sem && !xSemaphoreTake(sem, 0) && xSemaphoreGive(sem) && xSemaphoreTake(sem, 0));
    auto set = xQueueCreateSet(1);
    CHECK(set && xQueueAddToSet(sem, set) && xSemaphoreGive(sem));
    CHECK(xQueueSelectFromSet(set, 0) == sem && xSemaphoreTake(sem, 0));
    CHECK(xQueueRemoveFromSet(sem, set));
    vQueueDelete(set);
    vSemaphoreDelete(sem);
    auto mutex = xSemaphoreCreateRecursiveMutexStatic(&storage);
    CHECK(mutex && xSemaphoreTakeRecursive(mutex, 0) && xSemaphoreTakeRecursive(mutex, 0));
    CHECK(xSemaphoreGetMutexHolder(mutex) == xTaskGetCurrentTaskHandle());
    CHECK(xSemaphoreGiveRecursive(mutex) && xSemaphoreGiveRecursive(mutex));
    CHECK(!xSemaphoreGetMutexHolder(mutex));
    vSemaphoreDelete(mutex);
    auto stream = xStreamBufferCreate(12, 1);
    uint8_t bytes[10] = {1, 2, 3, 4}, received[10] = {};
    CHECK(stream && xStreamBufferSend(stream, bytes, 10, 0) == 10);
    CHECK(xStreamBufferReceive(stream, received, 10, 0) == 10);
    CHECK(xStreamBufferSend(stream, bytes, 4, 0) == 4 && xStreamBufferReceive(stream, received, 4, 0) == 4);
    CHECK(!std::memcmp(bytes, received, 4));
    vStreamBufferDelete(stream);
    auto messages = xMessageBufferCreate(32);
    CHECK(messages && xMessageBufferSend(messages, bytes, 10, 0) == 10);
    CHECK(!xMessageBufferReceive(messages, received, 4, 0));
    CHECK(xMessageBufferReceive(messages, received, 10, 0) == 10 && !std::memcmp(bytes, received, 10));
    vMessageBufferDelete(messages);
    auto mailbox = xQueueCreate(1, sizeof(unsigned));
    unsigned a = 11, b = 12, result = 0;
    CHECK(mailbox && xQueueOverwrite(mailbox, &a) && xQueueOverwrite(mailbox, &b));
    CHECK(!uxQueueSpacesAvailable(mailbox) && xQueueReceive(mailbox, &result, 0) && result == b);
    CHECK(xQueueSendToFront(mailbox, &a, 0) && xQueueReset(mailbox) && !uxQueueMessagesWaiting(mailbox));
    vQueueDelete(mailbox);
    StaticQueue_t ctrl;
    uint8_t data[8] = {0x12, 0, 0, 0, 0, 0, 0, 0x34};
    auto q = xQueueCreateStatic(2, 3, data + 1, &ctrl);
    uint8_t *queue_data = nullptr;
    StaticQueue_t *queue_ctrl = nullptr;
    CHECK(xQueueGetStaticBuffers(q, &queue_data, &queue_ctrl) && queue_data == data + 1 && queue_ctrl == &ctrl);
    uint8_t msg[] = {1, 2, 3}, rx[3] = {};
    CHECK(q && xQueueSend(q, msg, 0) && xQueueSend(q, msg, 0));
    CHECK(!xQueueSend(q, msg, pdMS_TO_TICKS(20)));
    CHECK(xQueueReceive(q, rx, 0) && xQueueReceive(q, rx, 0) && !std::memcmp(msg, rx, 3));
    CHECK(data[0] == 0x12 && data[7] == 0x34);
    vQueueDelete(q);
    auto ring = xRingbufferCreate(128, RINGBUF_TYPE_NOSPLIT);
    CHECK(ring && xRingbufferSend(ring, msg, 3, 0));
    size_t n;
    void *item = xRingbufferReceive(ring, &n, 0);
    CHECK(item && n == 3 && !std::memcmp(item, msg, 3));
    vRingbufferReturnItem(ring, item);
    vRingbufferDelete(ring);

    auto group = xEventGroupCreate();
    CHECK(group && xTaskCreate(
                       [](void *arg) {
                           auto g = static_cast<EventGroupHandle_t>(arg);
                           vTaskDelay(pdMS_TO_TICKS(20));
                           xEventGroupSetBits(g, 3);
                           vTaskDelete(nullptr);
                       },
                       "worker", 3072, group, 3, nullptr) == pdPASS);
    CHECK(xEventGroupWaitBits(group, 3, pdTRUE, pdTRUE, pdMS_TO_TICKS(1000)) == 3);
    CHECK(!xEventGroupGetBits(group));
    vEventGroupDelete(group);

    auto self = xTaskGetCurrentTaskHandle();
    uint32_t value;
#if configTASK_NOTIFICATION_ARRAY_ENTRIES > 1
    CHECK(xTaskNotifyAndQueryIndexed(self, 1, 0, eIncrement, &value) && value == 0);
    CHECK(ulTaskNotifyTakeIndexed(1, pdTRUE, 0) == 1);
#endif
    CHECK(xTaskNotify(self, 5, eSetBits));
    CHECK(!xTaskNotifyAndQuery(self, 1, eSetValueWithoutOverwrite, &value) && value == 5);
    CHECK(xTaskNotifyWait(0, UINT32_MAX, &value, 0) && value == 5);

    auto timer = xTimerCreate("soft", pdMS_TO_TICKS(20), pdFALSE, xTaskGetCurrentTaskHandle(), [](TimerHandle_t t) {
        xTaskNotifyGive(static_cast<TaskHandle_t>(pvTimerGetTimerID(t)));
    });
    CHECK(timer && xTimerStart(timer, 0));
    CHECK(ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500)) == 1);
    CHECK(xTimerDelete(timer, 0));
    StaticTimer_t storage_timer;
    timer = xTimerCreateStatic(
        "static_timer", pdMS_TO_TICKS(10), pdFALSE, self,
        [](TimerHandle_t t) { xTaskNotifyGive(static_cast<TaskHandle_t>(pvTimerGetTimerID(t))); }, &storage_timer);
    CHECK(timer && xTimerStart(timer, 0));
    CHECK(ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500)) == 1);
    CHECK(xTimerDelete(timer, pdMS_TO_TICKS(100)));
    // The FreeRTOS timer daemon processes deletion asynchronously.
    vTaskDelay(pdMS_TO_TICKS(20));
}

static void check_clock()
{
    auto wake = xSemaphoreCreateBinary();
    CHECK(wake);
    esp_timer_create_args_t cfg = {};
    cfg.callback = [](void *arg) { xSemaphoreGive(static_cast<SemaphoreHandle_t>(arg)); };
    cfg.arg = wake;
    cfg.name = "test";
    esp_timer_handle_t t;
    ESP_ERROR_CHECK(esp_timer_create(&cfg, &t));
    auto before = esp_timer_get_time();
    ESP_ERROR_CHECK(esp_timer_start_once(t, 80000));
    CHECK(xSemaphoreTake(wake, pdMS_TO_TICKS(500)));
    CHECK(esp_timer_get_time() - before >= 79900);
    ESP_ERROR_CHECK(esp_timer_start_periodic(t, 20000));
    for (int i = 0; i < 5; i++)
        CHECK(xSemaphoreTake(wake, pdMS_TO_TICKS(500)));
    ESP_ERROR_CHECK(esp_timer_stop(t));
    ESP_ERROR_CHECK(esp_timer_delete(t));
    vSemaphoreDelete(wake);
}

#ifdef CONFIG_TEST_RUNTIME_STRESS
struct Packet {
    unsigned producer, sequence, checksum;
};
struct Producer {
    QueueHandle_t queue;
    EventGroupHandle_t group;
    TaskHandle_t parent;
    unsigned id;
};
static constexpr unsigned packets = 128;

static void produce(void *arg)
{
    const Producer p = *static_cast<Producer *>(arg);
    CHECK((xEventGroupSync(p.group, 1U << p.id, 7, pdMS_TO_TICKS(2000)) & 7) == 7);
    for (unsigned i = 0; i < packets; ++i) {
        const Packet item = {p.id, i, ~(p.id ^ i)};
        CHECK(xQueueSend(p.queue, &item, pdMS_TO_TICKS(2000)) == pdPASS);
    }
    CHECK(xTaskNotifyGive(p.parent));
    vTaskDelete(nullptr);
}

static void stress_runtime()
{
    size_t baseline = 0;
    for (unsigned round = 1; round <= 100; ++round) {
        check_memory();
        check_static_task();
        check_ipc();
        auto queue = xQueueCreate(3, sizeof(Packet));
        auto group = xEventGroupCreate();
        CHECK(queue && group);
        Producer producers[2];
        for (unsigned i = 0; i < 2; ++i) {
            producers[i] = {queue, group, xTaskGetCurrentTaskHandle(), i};
            CHECK(xTaskCreate(produce, "producer", 3072, &producers[i], 3, nullptr) == pdPASS);
        }
        CHECK((xEventGroupSync(group, 4, 7, pdMS_TO_TICKS(2000)) & 7) == 7);
        unsigned next[2] = {};
        for (unsigned i = 0; i < packets * 2; ++i) {
            Packet item;
            CHECK(xQueueReceive(queue, &item, pdMS_TO_TICKS(2000)));
            CHECK(item.producer < 2 && item.sequence == next[item.producer]);
            CHECK(item.checksum == ~(item.producer ^ item.sequence));
            ++next[item.producer];
        }
        CHECK(next[0] == packets && next[1] == packets);
        for (unsigned i = 0; i < 2; ++i)
            CHECK(ulTaskNotifyTake(pdFALSE, pdMS_TO_TICKS(2000)) != 0);
        CHECK(!uxQueueMessagesWaiting(queue) && !xEventGroupGetBits(group));
        vQueueDelete(queue);
        vEventGroupDelete(group);
        // Let the idle task reclaim terminated workers before measuring.
        vTaskDelay(pdMS_TO_TICKS(20));
        const size_t available = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
        if (round == 1)
            baseline = available;
        CHECK(available + 1024 >= baseline);
        if (round == 1 || round % 10 == 0)
            std::printf("stress: round %u packets %u free SRAM %u\n", round, round * packets * 2, (unsigned)available);
    }
    std::puts("Runtime stress PASS");
}
#endif

static void check_nvs()
{
    ESP_ERROR_CHECK(nvs_flash_init());
    nvs_handle_t handle;
    ESP_ERROR_CHECK(nvs_open("compat", NVS_READWRITE, &handle));
    uint32_t boot = 0;
    auto err = nvs_get_u32(handle, "boots", &boot);
    if (err != ESP_ERR_NVS_NOT_FOUND)
        ESP_ERROR_CHECK(err);
    ESP_ERROR_CHECK(nvs_set_u32(handle, "boots", ++boot));
    ESP_ERROR_CHECK(nvs_commit(handle));
    nvs_close(handle);
    std::printf("NVS boots=%lu\n", (unsigned long)boot);
}

static void check_touch()
{
    i2c_master_bus_config_t cfg = {};
    cfg.i2c_port = I2C_NUM_1;
    cfg.scl_io_num = gpio_num_t(CONFIG_TEST_SCL);
    cfg.sda_io_num = gpio_num_t(CONFIG_TEST_SDA);
    cfg.clk_source = I2C_CLK_SRC_DEFAULT;
    i2c_master_bus_handle_t bus;
    ESP_ERROR_CHECK(i2c_new_master_bus(&cfg, &bus));
    ESP_ERROR_CHECK(i2c_master_probe(bus, 0x38, 100));
    i2c_device_config_t dev = {};
    dev.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    dev.device_address = 0x38;
    dev.scl_speed_hz = 100000;
    i2c_master_dev_handle_t tp;
    ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &dev, &tp));
    // Match the board driver: enable trigger mode and verify its register.
    for (uint8_t value : {0, 1}) {
        const uint8_t trigger[] = {0xa4, value};
        uint8_t mode = 0xff;
        ESP_ERROR_CHECK(i2c_master_transmit(tp, trigger, sizeof(trigger), 100));
        ESP_ERROR_CHECK(i2c_master_transmit_receive(tp, trigger, 1, &mode, 1, 100));
        std::printf("FT5446 mode=%02x\n", mode);
        CHECK(mode == value);
    }
    ESP_ERROR_CHECK(i2c_master_bus_rm_device(tp));
    ESP_ERROR_CHECK(i2c_del_master_bus(bus));
}
[[maybe_unused]] static void check_spi()
{
    spi_bus_config_t cfg = {};
    cfg.mosi_io_num = CONFIG_TEST_MOSI;
    cfg.miso_io_num = CONFIG_TEST_MISO;
    cfg.sclk_io_num = CONFIG_TEST_SCLK;
    cfg.quadwp_io_num = cfg.quadhd_io_num = -1;
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &cfg, SPI_DMA_DISABLED));
    spi_device_interface_config_t dev = {};
    dev.clock_speed_hz = 1000000;
    dev.spics_io_num = CONFIG_TEST_CS;
    dev.queue_size = 1;
    spi_device_handle_t spi;
    ESP_ERROR_CHECK(spi_bus_add_device(SPI2_HOST, &dev, &spi));
    uint8_t tx[] = {0xa5, 0x5a, 0, 0xff, 0x81, 0x17}, rx[sizeof(tx)] = {};
    spi_transaction_t tr = {};
    tr.length = 8 * sizeof(tx);
    tr.tx_buffer = tx;
    tr.rx_buffer = rx;
    ESP_ERROR_CHECK(spi_device_transmit(spi, &tr));
    CHECK(!std::memcmp(tx, rx, sizeof(tx)));
    std::memset(rx, 0, sizeof rx);
    ESP_ERROR_CHECK(spi_device_queue_trans(spi, &tr, pdMS_TO_TICKS(200)));
    spi_transaction_t *done = nullptr;
    ESP_ERROR_CHECK(spi_device_get_trans_result(spi, &done, pdMS_TO_TICKS(200)));
    CHECK(done == &tr && !std::memcmp(tx, rx, sizeof tx));
    ESP_ERROR_CHECK(spi_bus_remove_device(spi));
    ESP_ERROR_CHECK(spi_bus_free(SPI2_HOST));
}

extern "C" void app_main()
{
    std::puts("Checking heap and C++ constructors");
    check_memory();
    std::puts("Checking FreeRTOS IPC");
    check_static_task();
    check_ipc();
    std::puts("Checking esp_timer");
    check_clock();
#if CONFIG_IDF_TARGET_SF32LB57
    // Never pass a writable partition to a negative encryption test.
    nvs_sec_cfg_t keys = {};
    CHECK(nvs_flash_secure_init(&keys) == ESP_ERR_NOT_SUPPORTED);
    CHECK(nvs_flash_generate_keys(nullptr, &keys) == ESP_ERR_NOT_SUPPORTED);
    CHECK(nvs_flash_read_security_cfg(nullptr, &keys) == ESP_ERR_NOT_SUPPORTED);
    std::puts("NVS encryption rejected");
#endif
#ifdef CONFIG_TEST_RUNTIME_STRESS
    stress_runtime();
    return;
#endif
    check_nvs();
    std::puts("Runtime PASS");
    check_touch();
    std::puts("I2C PASS");
#ifdef CONFIG_TEST_SPI_LOOPBACK
    check_spi();
    std::puts("SPI PASS");
#else
    std::puts("SPI SKIP (no fixture configured)");
#endif
    button = xSemaphoreCreateBinary();
    CHECK(button);
    gpio_config_t c = {};
    c.pin_bit_mask = 1ULL << CONFIG_TEST_BUTTON;
    c.mode = GPIO_MODE_INPUT;
#ifdef CONFIG_TEST_BUTTON_ACTIVE_HIGH
    c.intr_type = GPIO_INTR_POSEDGE;
#else
    c.pull_up_en = GPIO_PULLUP_ENABLE;
    c.intr_type = GPIO_INTR_NEGEDGE;
#endif
    ESP_ERROR_CHECK(gpio_config(&c));
    ESP_ERROR_CHECK(gpio_install_isr_service(0));
    ESP_ERROR_CHECK(gpio_isr_handler_add(
        gpio_num_t(CONFIG_TEST_BUTTON),
        [](void *) {
            BaseType_t higher = pdFALSE;
            xSemaphoreGiveFromISR(button, &higher);
            if (higher)
                portYIELD_FROM_ISR();
        },
        nullptr));
    std::printf("Press button on GPIO %d (initial level %d)\n", CONFIG_TEST_BUTTON,
                gpio_get_level(gpio_num_t(CONFIG_TEST_BUTTON)));
    CHECK(xSemaphoreTake(button, portMAX_DELAY));
    ESP_ERROR_CHECK(gpio_isr_handler_remove(gpio_num_t(CONFIG_TEST_BUTTON)));
    gpio_uninstall_isr_service();
    vSemaphoreDelete(button);
    std::puts("GPIO PASS");
#ifdef CONFIG_TEST_SPI_LOOPBACK
    std::puts("Compatibility PASS");
#endif
}
