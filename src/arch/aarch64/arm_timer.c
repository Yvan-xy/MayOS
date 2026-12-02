/* The ARM generic timer: the scheduler's clock.
 *
 * Limine enters the kernel at EL1, or at EL2 with VHE (HCR_EL2.E2H) when
 * the firmware runs at EL2. At EL1 we use the EL1 virtual timer. With VHE
 * the CNTP_*_EL0 encodings reach the EL2 physical timer (CNTHP), which
 * every board with EL2 wires up (QEMU before 9.0 doesn't wire the EL2
 * virtual timer, which the CNTV_*_EL0 encodings would reach). The device
 * tree gives both interrupt IDs (board.c). */
#include <system.h>
#include <arch/cpu.h>
#include <arch/board.h>
#include <kernel/timer.h>
#include <kernel/interrupt.h>

#define CTL_ENABLE  (1 << 0)
#define CTL_ISTATUS (1 << 2)    // the timer condition is met

static uint64_t interval;   // counter ticks per HZ
static bool el2;

static uint64_t timer_ctl(void) {
    return el2 ? read_sysreg(cntp_ctl_el0) : read_sysreg(cntv_ctl_el0);
}

static void timer_set(uint64_t tval, uint64_t ctl) {
    if (el2) {
        write_sysreg(tval, cntp_tval_el0);
        write_sysreg(ctl, cntp_ctl_el0);
    } else {
        write_sysreg(tval, cntv_tval_el0);
        write_sysreg(ctl, cntv_ctl_el0);
    }
    __asm__ __volatile__ ("isb");   // the line drops before we go on
}

static void timer_irq(uint32_t irq UNUSED) {
    /* The GIC was acknowledged before we got here, and the line may still
     * have been high: only count a tick that is really due. */
    if (!(timer_ctl() & CTL_ISTATUS)) {
        return;
    }
    timer_set(interval, CTL_ENABLE);    // the next one
    timer_tick();
}

void arm_timer_init(void) {
    el2 = ((read_sysreg(CurrentEL) >> 2) & 3) == 2;
    write_sysreg(0, cntkctl_el1);   // user programs may not touch the timers
    interval = read_sysreg(cntfrq_el0) / HZ;
    timer_set(interval, CTL_ENABLE);
    irq_register(el2 ? board.timer_el2_irq : board.timer_irq, timer_irq);
}
