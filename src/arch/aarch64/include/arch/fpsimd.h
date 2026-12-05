#ifndef MAY_ARCH_FPSIMD_H
#define MAY_ARCH_FPSIMD_H

#include <stdint.h>
#include <arch/regs.h>

/* A program's FP/SIMD registers (entry.S saves and loads them). */
struct fpsimd_state {
    uint64_t q[64];     // q0..q31, 128 bits each
    uint64_t fpcr;
    uint64_t fpsr;
} __attribute__((aligned(16)));

_Static_assert(sizeof(struct fpsimd_state) == FPSIMD_STATE_SIZE, "entry.S's layout");

void fpsimd_save(struct fpsimd_state* s);
void fpsimd_load(const struct fpsimd_state* s);

/* A new program's FP/SIMD state: all zero (round to nearest, no traps). */
extern const struct fpsimd_state fpsimd_reset;

#endif
