#include <system.h>
#include <lib/debug.h>
#include <kernel/timer.h>
#include <kernel/thread.h>
#include <kernel/interrupt.h>

volatile uint32_t timer_ticks = 0;

/* Times are tick counts, which wrap around (after 49 days at HZ 1000), so
 * they are compared by their difference. */
static bool tick_reached(uint32_t when) {
    return (int32_t)(timer_ticks - when) >= 0;
}

/* The earliest time a thread is to be woken, if any: timer_tick only looks
 * through the threads then. Interrupts off. */
static bool have_event;
static uint32_t next_event;

static void event_at(uint32_t when) {
    if (!have_event || (int32_t)(when - next_event) < 0) {
        next_event = when;
        have_event = true;
    }
}

// list_traversal: wake t if its time has come, else count it for the next event
static bool run_event(list_elem* elem, intptr_t arg UNUSED) {
    struct task_struct* t = elem2entry(struct task_struct, all_list_tag, elem);
    if (t->sleeping) {
        if (tick_reached(t->wake_tick)) {
            t->sleeping = false;
            thread_unblock(t);
        } else {
            event_at(t->wake_tick);
        }
    }
    return false;
}

/* Count the tick, wake the sleepers whose time has come, and preempt the
 * running thread when its slice is used up. Called from the timer
 * interrupt, interrupts off. */
void timer_tick(void) {
    timer_ticks++;

    struct task_struct* cur_thread = running_thread();
    ASSERT(cur_thread->stack_magic == STACK_MAGIC);     // Check if stack overflow

    if (have_event && tick_reached(next_event)) {
        have_event = false;
        list_traversal(&thread_all_list, run_event, 0);
    }

    cur_thread->elapsed_ticks++;
    if (cur_thread->ticks == 0) {
        schedule();
    } else {
        cur_thread->ticks--;
    }
}

static uint32_t sleep_ms(uint32_t ms) {
    if (ms == 0) {
        return 0;
    }
    if (ms > MSLEEP_MAX) {
        ms = MSLEEP_MAX;
    }
    struct task_struct* cur = running_thread();
    INTR_STATUS old = close_intr();
    // ms * HZ / 1000, rounded up, in 32 bits (no 64-bit division on i386)
    cur->wake_tick = timer_ticks + ms / 1000 * HZ + DIV_ROUND_UP(ms % 1000 * HZ, 1000);
    cur->sleeping = true;
    event_at(cur->wake_tick);
    while (cur->sleeping) {
        thread_block(TASK_BLOCKED);
    }
    set_intr_status(old);
    return 0;
}

uint32_t sys_msleep(uint32_t ms) {
    return sleep_ms(ms);
}

void mtime_sleep(uint32_t ms) {
    sleep_ms(ms);
}

uint32_t sys_uptime(void) {
    uint32_t ticks = timer_ticks;
    return ticks / HZ * 1000 + ticks % HZ * 1000 / HZ;
}
