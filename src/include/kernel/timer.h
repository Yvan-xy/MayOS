#ifndef MAY_KERNEL_TIMER_H
#define MAY_KERNEL_TIMER_H

#include <stdint.h>

/* The arch's timer interrupts HZ times a second and calls timer_tick().
 * A thread's time slice is task_struct.priority ticks. */
#define HZ 1000

extern volatile uint32_t timer_ticks;   // since boot

void timer_tick(void);

/* Sleep for ms milliseconds (at most MSLEEP_MAX), rounded up to whole
 * ticks. Returns 0, or the milliseconds left if a signal ended the sleep
 * early. */
#define MSLEEP_MAX (1000u * 1000 * 1000)
uint32_t sys_msleep(uint32_t ms);
void mtime_sleep(uint32_t ms);  // the same for drivers, which signals don't cut short

/* SIGALRM to the caller in that many seconds (0: none), replacing an
 * earlier alarm; returns the seconds that one had left. */
uint32_t sys_alarm(uint32_t seconds);

uint32_t sys_uptime(void);      // milliseconds since boot

#endif
