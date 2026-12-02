/* Turning interrupts on and off, on top of the arch's arch/cpu.h. */
#include <kernel/interrupt.h>

INTR_STATUS get_intr_status(void) {
    return arch_intr_enabled() ? INTR_ON : INTR_OFF;
}

INTR_STATUS open_intr(void) {
    INTR_STATUS old_status = get_intr_status();
    if (old_status == INTR_OFF) {
        arch_intr_enable();
    }
    return old_status;
}

INTR_STATUS close_intr(void) {
    INTR_STATUS old_status = get_intr_status();
    if (old_status == INTR_ON) {
        arch_intr_disable();
    }
    return old_status;
}

INTR_STATUS set_intr_status(INTR_STATUS status) {
    return status == INTR_ON ? open_intr() : close_intr();
}
