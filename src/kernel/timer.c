#include <system.h>
#include <lib/debug.h>
#include <kernel/timer.h>
#include <kernel/thread.h>

volatile uint32_t timer_ticks = 0;

/* Count the tick and preempt the running thread when its slice is used up.
 * Called from the timer interrupt, interrupts off. */
void timer_tick(void) {
    timer_ticks++;

    struct task_struct* cur_thread = running_thread();
    ASSERT(cur_thread->stack_magic == STACK_MAGIC);     // Check if stack overflow

    cur_thread->elapsed_ticks++;
    if (cur_thread->ticks == 0) {
        schedule();
    } else {
        cur_thread->ticks--;
    }
}

void ticks_to_sleep(uint32_t sleep_ticks) {
    uint32_t start_tick = timer_ticks;
    while (timer_ticks - start_tick < sleep_ticks) {
        thread_yield();
    }
}

void mtime_sleep(uint32_t m_seconds) {
    uint32_t sleep_ticks = DIV_ROUND_UP(m_seconds * HZ, 1000);
    ASSERT(sleep_ticks > 0);
    ticks_to_sleep(sleep_ticks);
}
