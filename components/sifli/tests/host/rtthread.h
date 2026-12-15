// SPDX-License-Identifier: Apache-2.0
#pragma once
// Single-threaded nonblocking tests. Fail immediately if anything would block.
#include <stdint.h>
#include <stdlib.h>
#include <stddef.h>
#include <assert.h>
#define RT_EOK 0
#define RT_IPC_FLAG_PRIO 1
#define RT_TIMER_CTRL_SET_TIME 1
#define RT_EVENT_FLAG_AND 1
#define RT_EVENT_FLAG_OR 2
#define RT_EVENT_FLAG_CLEAR 4
typedef uint32_t rt_tick_t;
extern rt_tick_t now;
extern int masked;
typedef struct list {
    struct list *next, *prev;
} rt_list_t;
typedef struct rt_thread {
    rt_list_t tlist;
    int current_priority, thread_timer;
    uint32_t event_set, event_info;
} *rt_thread_t;
typedef struct rt_mutex {
    rt_thread_t owner;
} *rt_mutex_t;
#define rt_list_entry(p, t, member) ((t *)((char *)(p) - offsetof(t, member)))
static inline void rt_list_init(rt_list_t *list) { list->prev = list->next = list; }
static inline rt_thread_t rt_thread_self(void)
{
    static struct rt_thread self;
    return &self;
}
static inline long rt_hw_interrupt_disable(void)
{
    int old = masked;
    masked = 1;
    return old;
}
static inline void rt_hw_interrupt_enable(long saved) { masked = saved; }
static inline int rt_interrupt_get_nest(void) { return 0; }
static inline rt_tick_t rt_tick_get(void) { return now; }
static inline void rt_schedule(void) { assert(!masked); }
#define rt_thread_suspend(...) abort()
#define rt_thread_resume(...) abort()
#define rt_timer_control(timer, cmd, value) ((void)(value), abort())
#define rt_timer_start(...) abort()
#define rt_list_insert_before(...) abort()
#define rt_mutex_init(...) (abort(), -1)
#define rt_mutex_take(...) (abort(), -1)
#define rt_mutex_release(...) (abort(), -1)
#define rt_mutex_detach(...) abort()
