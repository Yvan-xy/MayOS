/* The GICv2 interrupt controller: kernel/interrupt.h's irq_register, and
 * the IRQ exception's dispatcher. Interrupt IDs: 16-31 are private to the
 * CPU (PPIs, e.g. its timer), 32 and up are shared devices (SPIs). */
#include <system.h>
#include <lib/debug.h>
#include <arch/regs.h>
#include <arch/board.h>
#include <kernel/mmu.h>
#include <kernel/signal.h>
#include <kernel/interrupt.h>

#define GICD_CTLR           0x000
#define GICD_TYPER          0x004
#define GICD_ISENABLER      0x100
#define GICD_ICENABLER      0x180
#define GICD_IPRIORITYR     0x400
#define GICD_ITARGETSR      0x800

#define GICC_CTLR           0x000
#define GICC_PMR            0x004
#define GICC_BPR            0x008
#define GICC_IAR            0x00c
#define GICC_EOIR           0x010

#define MAX_IRQS            1020
#define SPURIOUS            1020    // IAR values from here on mean "none"

static volatile uint32_t* gicd;
static volatile uint32_t* gicc;
static irq_handler_fn* handlers[MAX_IRQS];

static inline uint32_t reg_read(volatile uint32_t* base, uint32_t off) {
    return base[off / 4];
}

static inline void reg_write(volatile uint32_t* base, uint32_t off, uint32_t val) {
    base[off / 4] = val;
}

void gic_init(void) {
    gicd = phys_to_virt(board.gicd.base);
    gicc = phys_to_virt(board.gicc.base);

    reg_write(gicd, GICD_CTLR, 0);
    uint32_t lines = ((reg_read(gicd, GICD_TYPER) & 0x1f) + 1) * 32;
    uint32_t i;
    for (i = 0; i < lines; i += 32) {
        reg_write(gicd, GICD_ICENABLER + i / 8, 0xffffffff);    // all off
    }
    for (i = 0; i < lines; i += 4) {
        reg_write(gicd, GICD_IPRIORITYR + i, 0xa0a0a0a0);       // one priority
        if (i >= 32) {
            reg_write(gicd, GICD_ITARGETSR + i, 0x01010101);    // SPIs to CPU 0
        }
    }
    reg_write(gicd, GICD_CTLR, 1);

    reg_write(gicc, GICC_PMR, 0xf0);    // let every priority above 0xf0 through
    reg_write(gicc, GICC_BPR, 0);
    reg_write(gicc, GICC_CTLR, 1);
}

void irq_register(uint32_t irq, irq_handler_fn* handler) {
    ASSERT(irq < MAX_IRQS);
    handlers[irq] = handler;
    reg_write(gicd, GICD_ISENABLER + (irq / 32) * 4, 1u << (irq % 32));
}

/* The IRQ exception (entry.S), interrupts masked. Acknowledge first: the
 * handler may switch threads and not come back here for a long time, so
 * it must silence its device before it does. */
void irq_dispatch(struct regs* r) {
    for (;;) {
        uint32_t iar = reg_read(gicc, GICC_IAR);
        uint32_t irq = iar & 0x3ff;
        if (irq >= SPURIOUS) {
            break;
        }
        reg_write(gicc, GICC_EOIR, iar);
        if (handlers[irq]) {
            handlers[irq](irq);
        }
    }
    if ((r->spsr & SPSR_MODE_MASK) == SPSR_EL0T) {
        signal_deliver(r, false);   // e.g. Ctrl-C, or a signal sent while it was preempted
    }
}
