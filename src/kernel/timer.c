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

/* list_traversal: wake t, or send it SIGALRM, if the time has come; else
 * count it for the next event. */
static bool run_event(list_elem* elem, intptr_t arg UNUSED) {
    struct task_struct* t = elem2entry(struct task_struct, all_list_tag, elem);
    if (t->sleeping) {
        if (tick_reached(t->wake_tick)) {
            t->sleeping = false;
            if (t->status == TASK_BLOCKED) {    // else a signal woke it already
                thread_unblock(t);
            }
        } else {
            event_at(t->wake_tick);
        }
    }
    if (t->alarm_set) {
        if (tick_reached(t->alarm_tick)) {
            t->alarm_set = false;
            signal_send(t, SIGALRM);
        } else {
            event_at(t->alarm_tick);
        }
    }
    return false;
}

// ms in ticks, rounded up, in 32 bits (no 64-bit division on i386)
static uint32_t ms_to_ticks(uint32_t ms) {
    return ms / 1000 * HZ + DIV_ROUND_UP(ms % 1000 * HZ, 1000);
}

static uint32_t ticks_to_ms(uint32_t ticks) {
    return ticks / HZ * 1000 + DIV_ROUND_UP(ticks % HZ * 1000, HZ);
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

/* Sleep ms; a signal may cut it short if interruptible: then the ms left. */
static uint32_t sleep_ms(uint32_t ms, bool interruptible) {
    if (ms == 0) {
        return 0;
    }
    if (ms > MSLEEP_MAX) {
        ms = MSLEEP_MAX;
    }
    struct task_struct* cur = running_thread();
    uint32_t left = 0;
    INTR_STATUS old = close_intr();
    cur->wake_tick = timer_ticks + ms_to_ticks(ms);
    cur->sleeping = true;
    event_at(cur->wake_tick);
    while (cur->sleeping) {
        if (!interruptible) {
            thread_block(TASK_BLOCKED);
        } else if (!thread_wait(NULL, TASK_BLOCKED) && cur->sleeping) {
            cur->sleeping = false;
            left = tick_reached(cur->wake_tick) ? 0 : ticks_to_ms(cur->wake_tick - timer_ticks);
        }
    }
    set_intr_status(old);
    return left;
}

/* A signal that runs a handler ends the sleep: msleep returns the ms
 * left. One that stops the process only pauses it: once continued, it
 * sleeps for the rest. */
int32_t sys_msleep(uint32_t ms) {
    uint32_t left = sleep_ms(ms, true);
    if (left == 0) {
        return 0;
    }
    running_thread()->sleep_left = left;
    return ERESTARTSLEEP;
}

void mtime_sleep(uint32_t ms) {
    sleep_ms(ms, false);
}

uint32_t sys_alarm(uint32_t seconds) {
    struct task_struct* cur = running_thread();
    uint32_t left = 0;
    if (seconds > MSLEEP_MAX / 1000) {
        seconds = MSLEEP_MAX / 1000;
    }
    INTR_STATUS old = close_intr();
    if (cur->alarm_set) {
        // whole seconds, rounded up: one due this very tick still counts
        left = tick_reached(cur->alarm_tick) ? 1
             : DIV_ROUND_UP(ticks_to_ms(cur->alarm_tick - timer_ticks), 1000);
    }
    cur->alarm_set = seconds != 0;
    if (seconds != 0) {
        cur->alarm_tick = timer_ticks + seconds * HZ;
        event_at(cur->alarm_tick);
    }
    set_intr_status(old);
    return left;
}

uint32_t sys_uptime(void) {
    uint32_t ticks = timer_ticks;
    return ticks / HZ * 1000 + ticks % HZ * 1000 / HZ;
}
