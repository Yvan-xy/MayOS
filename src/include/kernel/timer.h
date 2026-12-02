#ifndef MAY_KERNEL_TIMER_H
#define MAY_KERNEL_TIMER_H

#include <stdint.h>

/* The arch's timer interrupts HZ times a second and calls timer_tick().
 * A thread's time slice is task_struct.priority ticks. */
#define HZ 1000

extern volatile uint32_t timer_ticks;   // since boot

void timer_tick(void);
void ticks_to_sleep(uint32_t sleep_ticks);
void mtime_sleep(uint32_t m_seconds);

#endif
