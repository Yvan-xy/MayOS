/* The PC's 8253/8254 programmable interval timer, channel 0 on IRQ0: the
 * scheduler's clock. */
#include <system.h>
#include <arch/io.h>
#include <dev/pc.h>
#include <kernel/timer.h>
#include <kernel/interrupt.h>

#define PIT_HZ 1193180

static void pit_irq(uint32_t irq UNUSED) {
    timer_tick();
}

void pit_init(void) {
    int divisor = PIT_HZ / HZ;
    outportb(0x43, 0x36);               // channel 0, lobyte/hibyte, square wave
    outportb(0x40, divisor & 0xFF);
    outportb(0x40, divisor >> 8);
    irq_register(0, pit_irq);
}
