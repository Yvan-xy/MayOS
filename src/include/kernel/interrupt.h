#ifndef MAY_INTERUPT_H
#define MAY_INTERUPT_H

/* Interrupts (kernel/interrupt.c, and the arch's interrupt controller). */

#include <stdint.h>
#include <arch/cpu.h>

typedef enum _INTR_STATUS {
    INTR_OFF,
    INTR_ON
} INTR_STATUS;

/* Each returns the status before the call. */
INTR_STATUS open_intr(void);
INTR_STATUS close_intr(void);
INTR_STATUS set_intr_status(INTR_STATUS status);
INTR_STATUS get_intr_status(void);

/* Device interrupts. irq is the interrupt controller's number for the line
 * (the PIC's IRQ 0-15 on x86, the GIC's interrupt ID on aarch64). The
 * handler runs with interrupts off and may switch threads. Registering
 * unmasks the interrupt. Implemented by the arch. */
typedef void irq_handler_fn(uint32_t irq);
void irq_register(uint32_t irq, irq_handler_fn* handler);

#endif
