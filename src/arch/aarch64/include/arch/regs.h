#ifndef MAY_ARCH_REGS_H
#define MAY_ARCH_REGS_H

#define REGS_SIZE   (34 * 8)    // a multiple of 16, as sp must stay aligned

#ifndef __ASSEMBLER__
#include <stdint.h>

/* The trap frame entry.S saves on every exception (and restores on the way
 * out). Its size and offsets are used by entry.S: keep them in step. */
struct regs {
    uint64_t x[31];     // x0..x30
    uint64_t sp;        // SP_EL0: the user stack pointer
    uint64_t elr;       // ELR_EL1: where the exception returns to
    uint64_t spsr;      // SPSR_EL1: the PSTATE it returns with
};
#endif

#endif
