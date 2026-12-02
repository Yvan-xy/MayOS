#ifndef MAY_ARCH_REGS_H
#define MAY_ARCH_REGS_H

#define REGS_SIZE   (34 * 8)    // a multiple of 16, as sp must stay aligned

/* What switch_to pushes (struct thread_stack, context.c): x19-x30,
 * TPIDR_EL0 and a pad, then the FP/SIMD registers (16-byte aligned). */
#define THREAD_STACK_FP     112
#define FPSIMD_STATE_SIZE   528
#define THREAD_STACK_SIZE   (THREAD_STACK_FP + FPSIMD_STATE_SIZE)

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
