#include <lib/debug.h>
#include <kernel/thread.h>
#include <lib/printk.h>
#include <kernel/interrupt.h>

/* The PIT fires IRQ0 this many times per second. The scheduler's time slice
 * is task_struct.priority ticks, so this also sets how long a slice lasts. */
#define IRQ0_FREQUENCY          1000
#define mil_seconds_per_intr    (1000 / IRQ0_FREQUENCY)

void timer_phase(int hz) {
    int divisor = 1193180 / hz;       /* Calculate our divisor */
    outportb(0x43, 0x36);             /* Set our command byte 0x36 */
    outportb(0x40, divisor & 0xFF);   /* Set low byte of divisor */
    outportb(0x40, divisor >> 8);     /* Set high byte of divisor */
}

/* This will keep track of how many ticks that the system
*  has been running for */
volatile uint32_t timer_ticks = 0;

/* IRQ0: count ticks and preempt the running thread when its slice is used up. */
void timer_handler(struct regs *r) {
    /* Increment our 'tick count' */
    timer_ticks++;

    struct task_struct* cur_thread = running_thread();
    ASSERT(cur_thread->stack_magic == STACK_MAGIC);     // Check if stack overflow

    cur_thread->elapsed_ticks++;
    // printk("\ncur_thread name: %s\n", cur_thread->name);
    // printk("\nTicks: %d\n", cur_thread->ticks);
    if (cur_thread->ticks == 0) {
        schedule();
    } else {
        cur_thread->ticks--;
    }
    if (timer_ticks % 100 == 0) {
        // puts("1 second\n");
    }
}

/* Sets up the system clock by installing the timer handler
*  into IRQ0 */
void timer_install() {
    /* Installs 'timer_handler' to IRQ0 */
    irq_install_handler(0, timer_handler);
}

void ticks_to_sleep(uint32_t sleep_ticks) {
    uint32_t start_tick = timer_ticks;
    while (timer_ticks - start_tick < sleep_ticks) {
        thread_yield();
    }
}

void mtime_sleep(uint32_t m_seconds) {
    uint32_t sleep_ticks = DIV_ROUND_UP(m_seconds, mil_seconds_per_intr);
    ASSERT(sleep_ticks > 0);
    ticks_to_sleep(sleep_ticks);
}

void timer_init() {
    timer_phase(IRQ0_FREQUENCY);
    timer_install();
}