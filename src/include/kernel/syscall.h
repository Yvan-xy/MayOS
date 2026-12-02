#ifndef MAY_KERNEL_SYSCALL_H
#define MAY_KERNEL_SYSCALL_H

#include <stdint.h>

/* Called by the arch's syscall entry (kernel/syscall.c). Interrupts are on;
 * the result is returned to the program. */
intptr_t syscall_dispatch(uintptr_t nr, uintptr_t a0, uintptr_t a1, uintptr_t a2);

#endif
