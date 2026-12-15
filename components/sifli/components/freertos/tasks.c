// SPDX-License-Identifier: Apache-2.0
#include <rtthread.h>
#include <rthw.h>
#include "freertos/task.h"

#include "freertos/list.h"
#include <stdlib.h>
#include <string.h>
#include <inttypes.h>

struct notification {
    List_t waiters;
    uint32_t count;
    bool pending;
};

struct static_task {
    struct rt_thread thread;
    struct notification slots[configTASK_NOTIFICATION_ARRAY_ENTRIES];
};
_Static_assert(sizeof(struct static_task) <= sizeof(StaticTask_t), "static task storage");
static void cleanup(rt_thread_t task)
{
    free((void *)task->user_data);
    task->user_data = 0;
}
static void cleanup_static(rt_thread_t task)
{
    // The caller owns both the thread and its notification slots.
    task->user_data = 0;
}
static struct notification *slot(rt_thread_t task, unsigned i)
{
    if (!task)
        task = rt_thread_self();
    if (!task || !task->user_data || (task->cleanup != cleanup && task->cleanup != cleanup_static) ||
        i >= configTASK_NOTIFICATION_ARRAY_ENTRIES)
        return NULL;
    return (struct notification *)task->user_data + i;
}

BaseType_t xTaskNotifyIndexedFromISR(rt_thread_t task, unsigned i, uint32_t value, eNotifyAction action,
                                     BaseType_t *woken)
{
    return xTaskNotifyAndQueryIndexedFromISR(task, i, value, action, NULL, woken);
}

BaseType_t xTaskNotifyAndQueryIndexedFromISR(rt_thread_t task, unsigned i, uint32_t value, eNotifyAction action,
                                             uint32_t *previous_value, BaseType_t *woken)
{
    long level = rt_hw_interrupt_disable();
    struct notification *n = task ? slot(task, i) : NULL;
    if (!n) {
        rt_hw_interrupt_enable(level);
        return pdFAIL;
    }
    // Report the original value even when a pending notification prevents
    // eSetValueWithoutOverwrite, in the same critical section as the write.
    if (previous_value)
        *previous_value = n->count;
    switch (action) {
    case eIncrement:
        n->count++;
        break;
    case eSetBits:
        n->count |= value;
        break;
    case eSetValueWithoutOverwrite:
        if (n->pending) {
            rt_hw_interrupt_enable(level);
            return pdFAIL;
        }
        n->count = value;
        break;
    case eSetValueWithOverwrite:
        n->count = value;
        break;
    case eNoAction:
        break;
    default:
        rt_hw_interrupt_enable(level);
        return pdFAIL;
    }
    n->pending = true;
    bool higher = xTaskRemoveFromEventList(&n->waiters);
    if (higher && woken) {
        *woken = pdTRUE;
    }
    rt_hw_interrupt_enable(level);
    if (higher && !xPortInIsrContext()) {
        rt_schedule();
    }
    return pdPASS;
}

BaseType_t xTaskNotify(TaskHandle_t task, uint32_t value, eNotifyAction action)
{
    return xTaskNotifyFromISR(task, value, action, NULL);
}
BaseType_t xTaskNotifyGive(TaskHandle_t task) { return xTaskNotify(task, 0, eIncrement); }
void vTaskNotifyGiveFromISR(TaskHandle_t task, BaseType_t *woken) { xTaskNotifyFromISR(task, 0, eIncrement, woken); }

BaseType_t xTaskNotifyWaitIndexed(unsigned i, uint32_t entry, uint32_t exit_bits, uint32_t *value, TickType_t wait)
{
    rt_thread_t task = rt_thread_self();
    if (!slot(task, i))
        return pdFAIL;
    struct notification *n = slot(task, i);
    TimeOut_t start = rt_tick_get();
    long level = rt_hw_interrupt_disable();
    if (!n->pending)
        n->count &= ~entry;
    while (!n->pending && !xTaskCheckForTimeOut(&start, &wait)) {
        vTaskPlaceOnEventList(&n->waiters, wait);
        rt_schedule();
        rt_hw_interrupt_enable(level);
        level = rt_hw_interrupt_disable();
    }
    if (value)
        *value = n->count;
    bool pending = n->pending;
    if (pending)
        n->count &= ~exit_bits;
    n->pending = false;
    rt_hw_interrupt_enable(level);
    return pending;
}

uint32_t ulTaskNotifyTakeIndexed(unsigned i, BaseType_t clear, TickType_t wait)
{
    rt_thread_t task = rt_thread_self();
    if (!slot(task, i)) {
        return 0;
    }
    struct notification *n = slot(task, i);
    TimeOut_t start = rt_tick_get();
    long level = rt_hw_interrupt_disable();
    while (!n->count && !xTaskCheckForTimeOut(&start, &wait)) {
        vTaskPlaceOnEventList(&n->waiters, wait);
        rt_schedule();
        rt_hw_interrupt_enable(level);
        level = rt_hw_interrupt_disable();
    }
    n->pending = false;
    uint32_t count = n->count;
    n->count = (clear || !count) ? 0 : count - 1;
    rt_hw_interrupt_enable(level);
    return count;
}

_Static_assert(RT_TICK_PER_SECOND == 1000, "IDF ticks must match RT-Thread");

BaseType_t xTaskCreatePinnedToCoreWithCaps(TaskFunction_t fn, const char *name, uint32_t stack, void *arg,
                                          UBaseType_t priority, TaskHandle_t *out, BaseType_t core, UBaseType_t caps)
{
    // RT-Thread allocates task stacks from its internal SRAM heap.
    if (caps & ~(MALLOC_CAP_INTERNAL | MALLOC_CAP_DEFAULT | MALLOC_CAP_8BIT | MALLOC_CAP_32BIT))
        return pdFAIL;
    return xTaskCreatePinnedToCore(fn, name, stack, arg, priority, out, core);
}

BaseType_t xTaskCreatePinnedToCore(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, UBaseType_t priority,
                                   TaskHandle_t *out, BaseType_t core)
{
    if (!fn || stack < 256 || priority >= configMAX_PRIORITIES || (core != 0 && core != tskNO_AFFINITY)) {
        return pdFAIL;
    }
    rt_thread_t t = rt_thread_create(name ? name : "task", fn, arg, stack, 30 - priority, 10);
    if (!t) {
        return pdFAIL;
    }
    struct notification *n = calloc(configTASK_NOTIFICATION_ARRAY_ENTRIES, sizeof(*n));
    if (!n) {
        rt_thread_delete(t);
        return pdFAIL;
    }
    for (unsigned i = 0; i < configTASK_NOTIFICATION_ARRAY_ENTRIES; i++)
        vListInitialise(&n[i].waiters);
    t->user_data = (uint32_t)n;
    t->cleanup = cleanup;
    if (out) {
        *out = t;
    }
    if (rt_thread_startup(t) != RT_EOK) {
        rt_thread_delete(t);
        if (out)
            *out = NULL;
        return pdFAIL;
    }
    return pdPASS;
}

TaskHandle_t xTaskGetCurrentTaskHandle(void) { return rt_thread_self(); }
TickType_t xTaskGetTickCount(void) { return rt_tick_get(); }
UBaseType_t uxTaskPriorityGet(TaskHandle_t t)
{
    unsigned p = (t ? t : rt_thread_self())->current_priority;
    return p > 30 ? 0 : 30 - p;
}

void vTaskDelay(TickType_t ticks)
{
    if (!ticks) {
        rt_thread_yield();
    }
    while (ticks) {
        TickType_t part = ticks > INT32_MAX ? INT32_MAX : ticks;
        rt_thread_delay(part);
        ticks -= part;
    }
}

BaseType_t xTaskDelayUntil(TickType_t *last, TickType_t interval)
{
    *last += interval;
    int32_t delay = *last - rt_tick_get();
    if (delay > 0) {
        vTaskDelay(delay);
    }
    return delay > 0;
}

void vTaskDelete(TaskHandle_t t)
{
    if (!t)
        t = rt_thread_self();
    if (rt_object_is_systemobject((rt_object_t)t))
        rt_thread_detach(t);
    else
        rt_thread_delete(t);
    rt_schedule();
}

void vTaskSuspend(TaskHandle_t t)
{
    rt_thread_suspend(t ? t : rt_thread_self());
    rt_schedule();
}

void vTaskResume(TaskHandle_t t)
{
    rt_thread_resume(t);
    rt_schedule();
}

UBaseType_t uxTaskGetStackHighWaterMark(TaskHandle_t t)
{
    if (!t) {
        t = rt_thread_self();
    }
    const uint8_t *base = t->stack_addr;
    unsigned n = 0;
    while (n < t->stack_size && base[n] == '#') {
        n++;
    }
    return n;
}
BaseType_t xTaskNotifyFromISR(TaskHandle_t t, uint32_t v, eNotifyAction a, BaseType_t *w)
{
    return xTaskNotifyIndexedFromISR(t, 0, v, a, w);
}
BaseType_t xTaskNotifyWait(uint32_t a, uint32_t b, uint32_t *v, TickType_t w)
{
    return xTaskNotifyWaitIndexed(0, a, b, v, w);
}
uint32_t ulTaskNotifyTake(BaseType_t c, TickType_t w) { return ulTaskNotifyTakeIndexed(0, c, w); }
BaseType_t xTaskNotifyStateClearIndexed(TaskHandle_t t, unsigned i)
{
    struct notification *n = slot(t, i);
    if (!n)
        return pdFALSE;
    long irq = rt_hw_interrupt_disable();
    bool old = n->pending;
    n->pending = false;
    rt_hw_interrupt_enable(irq);
    return old;
}
uint32_t ulTaskNotifyValueClearIndexed(TaskHandle_t t, unsigned i, uint32_t mask)
{
    struct notification *n = slot(t, i);
    if (!n)
        return 0;
    long irq = rt_hw_interrupt_disable();
    uint32_t old = n->count;
    n->count &= ~mask;
    rt_hw_interrupt_enable(irq);
    return old;
}
TaskHandle_t xTaskCreateStaticPinnedToCore(TaskFunction_t fn, const char *name, uint32_t bytes, void *arg,
                                           UBaseType_t priority, StackType_t *stack, StaticTask_t *buf, BaseType_t core)
{
    if (!fn || !buf || !stack || bytes < 256 || priority >= configMAX_PRIORITIES || (core && core != tskNO_AFFINITY))
        return NULL;
    struct static_task *s = (void *)buf;
    *s = (struct static_task){0};
    if (rt_thread_init(&s->thread, name ? name : "static", fn, arg, stack, bytes, 30 - priority, 10))
        return NULL;
    for (unsigned i = 0; i < configTASK_NOTIFICATION_ARRAY_ENTRIES; i++)
        vListInitialise(&s->slots[i].waiters);
    s->thread.user_data = (uintptr_t)s->slots;
    s->thread.cleanup = cleanup_static;
    if (rt_thread_startup(&s->thread)) {
        rt_thread_detach(&s->thread);
        return NULL;
    }
    return &s->thread;
}
void vTaskPrioritySet(TaskHandle_t t, UBaseType_t priority)
{
    if (priority >= configMAX_PRIORITIES)
        return;
    uint8_t value = 30 - priority;
    rt_thread_control(t ? t : rt_thread_self(), RT_THREAD_CTRL_CHANGE_PRIORITY, &value);
    rt_schedule();
}
const char *pcTaskGetName(TaskHandle_t t) { return (t ? t : rt_thread_self())->name; }
eTaskState eTaskGetState(TaskHandle_t t)
{
    if (!t)
        return eInvalid;
    if (t == rt_thread_self())
        return eRunning;
    switch (t->stat & RT_THREAD_STAT_MASK) {
    case RT_THREAD_READY:
        return eReady;
    case RT_THREAD_RUNNING:
        return eRunning;
    case RT_THREAD_SUSPEND:
        return rt_list_isempty(&t->tlist) && !(t->thread_timer.parent.flag & RT_TIMER_FLAG_ACTIVATED) ? eSuspended
                                                                                                      : eBlocked;
    case RT_THREAD_CLOSE:
        return eDeleted;
    default:
        return eInvalid;
    }
}

// No allocation inside the scheduler. The SDK owns the TCB's user_data field
// for non-IDF threads, so keep elapsed counters separately.
extern int64_t esp_timer_get_time(void);
static struct {
    rt_thread_t task;
    uint64_t us;
} times[96];
static uint64_t previous, started;
static int find_counter(rt_thread_t t)
{
    int empty = -1;
    for (unsigned i = 0; i < sizeof times / sizeof *times; i++) {
        if (times[i].task == t)
            return i;
        if (!times[i].task && empty < 0)
            empty = i;
    }
    if (empty >= 0) {
        times[empty].task = t;
        times[empty].us = 0;
    }
    return empty;
}
static void charge(rt_thread_t from, rt_thread_t to)
{
    uint64_t now = esp_timer_get_time();
    int i = find_counter(from);
    if (i >= 0)
        times[i].us += now - previous;
    previous = now;
}
static void detach(struct rt_object *obj)
{
    if ((obj->type & ~RT_Object_Class_Static) != RT_Object_Class_Thread)
        return;
    long irq = rt_hw_interrupt_disable();
    for (unsigned i = 0; i < sizeof times / sizeof *times; i++)
        if (times[i].task == (rt_thread_t)obj)
            times[i].task = NULL;
    rt_hw_interrupt_enable(irq);
}
static int init_stats(void)
{
    started = previous = esp_timer_get_time();
    rt_object_detach_sethook(detach);
    rt_scheduler_sethook(charge);
    return RT_EOK;
}
INIT_ENV_EXPORT(init_stats);
UBaseType_t uxTaskGetNumberOfTasks(void)
{
    rt_list_t *head = &rt_object_get_information(RT_Object_Class_Thread)->object_list;
    long irq = rt_hw_interrupt_disable();
    unsigned n = rt_list_len(head);
    rt_hw_interrupt_enable(irq);
    return n;
}
UBaseType_t uxTaskGetSystemState(TaskStatus_t *out, UBaseType_t capacity, uint64_t *total)
{
    if (!out)
        return 0;
    rt_list_t *head = &rt_object_get_information(RT_Object_Class_Thread)->object_list;
    rt_enter_critical();
    unsigned n = 0;
    for (rt_list_t *it = head->next; it != head; it = it->next) {
        if (n == capacity) {
            n = 0;
            break;
        }
        rt_thread_t t = rt_list_entry(it, struct rt_thread, list);
        long irq = rt_hw_interrupt_disable();
        int i = find_counter(t);
        if (i < 0) {
            rt_hw_interrupt_enable(irq);
            n = 0;
            break;
        }
        out[n] = (TaskStatus_t){.xHandle = t,
                                .pcTaskName = t->name,
                                .xTaskNumber = i + 1,
                                .eCurrentState = eTaskGetState(t),
                                .uxCurrentPriority = uxTaskPriorityGet(t),
                                .uxBasePriority = t->init_priority > 30 ? 0 : 30 - t->init_priority,
                                .pxStackBase = t->stack_addr,
                                .ulRunTimeCounter =
                                    times[i].us + (t == rt_thread_self() ? esp_timer_get_time() - previous : 0)};
        rt_hw_interrupt_enable(irq);
        out[n++].usStackHighWaterMark = uxTaskGetStackHighWaterMark(t);
    }
    if (total)
        *total = esp_timer_get_time() - started;
    rt_exit_critical();
    return n;
}

TaskHandle_t xTaskGetHandle(const char *name) { return name ? rt_thread_find((char *)name) : NULL; }

// Legacy IDF API: the caller supplies space for all rows. Snapshot names
// before releasing the scheduler so deleting tasks cannot invalidate them.
static void format_tasks(char *out, bool runtime)
{
    if (!out)
        return;
    *out = 0;
    unsigned capacity = uxTaskGetNumberOfTasks();
    TaskStatus_t *rows = calloc(capacity, sizeof(*rows) + configMAX_TASK_NAME_LEN + 1);
    if (!rows)
        return;
    char *names = (void *)(rows + capacity);
    uint64_t total = 0;
    rt_enter_critical();
    unsigned count = uxTaskGetSystemState(rows, capacity, &total);
    for (unsigned i = 0; i < count; ++i) {
        char *dest = names + i * (configMAX_TASK_NAME_LEN + 1);
        memcpy(dest, rows[i].pcTaskName, configMAX_TASK_NAME_LEN);
        rows[i].pcTaskName = dest;
    }
    rt_exit_critical();
    for (unsigned i = 0; i < count; ++i) {
        const TaskStatus_t *row = &rows[i];
        if (runtime) {
            unsigned percent = total ? (unsigned)(row->ulRunTimeCounter * 100 / total) : 0;
            out += sprintf(out, "%s\t%" PRIu64 "\t%u%%\r\n", row->pcTaskName, row->ulRunTimeCounter, percent);
        } else {
            out += sprintf(out, "%s\t%c\t%u\t%u\t%u\r\n", row->pcTaskName, "XRBSD?"[row->eCurrentState],
                           row->uxCurrentPriority, row->usStackHighWaterMark, row->xTaskNumber);
        }
    }
    free(rows);
}
void vTaskList(char *out) { format_tasks(out, false); }
void vTaskGetRunTimeStats(char *out) { format_tasks(out, true); }
