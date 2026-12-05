#ifndef MAY_ARCH_REGS_H
#define MAY_ARCH_REGS_H

#include <stdint.h>

/* The trap frame: what start.s's interrupt, exception and syscall stubs
 * leave on the kernel stack (struct regs* is what the C handlers get).
 * A thread entering user mode returns through one (intr_exit). */
struct regs {
    uint32_t gs, fs, es, ds;      /* pushed the segs last */
    uint32_t edi, esi, ebp, esp, ebx, edx, ecx, eax;  /* pushed by 'pusha' */
    uint32_t int_no, err_code;    /* our 'push byte #' and ecodes do this; for int 0x80,
                                     err_code is the syscall number (start.s) */
    uint32_t eip, cs, eflags, useresp, ss;   /* pushed by the processor automatically */
};

#endif
