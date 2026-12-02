/* The ARM generic timer's EL1 virtual timer: the scheduler's clock. */
#include <system.h>
#include <arch/cpu.h>
#include <arch/virt.h>
#include <kernel/timer.h>
#include <kernel/interrupt.h>

#define CTL_ENABLE  1

static uint64_t interval;   // counter ticks per HZ

static void timer_irq(uint32_t irq UNUSED) {
    write_sysreg(interval, cntv_tval_el0);     // the next one; also lowers the line
    timer_tick();
}

void arm_timer_init(void) {
    interval = read_sysreg(cntfrq_el0) / HZ;
    write_sysreg(interval, cntv_tval_el0);
    write_sysreg(CTL_ENABLE, cntv_ctl_el0);
    irq_register(VIRT_TIMER_IRQ, timer_irq);
}
