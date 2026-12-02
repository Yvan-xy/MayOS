#ifndef MAY_ARCH_CPU_H
#define MAY_ARCH_CPU_H

/* aarch64 versions of the small CPU operations the generic kernel uses
 * (see kernel/interrupt.h and kernel/arch.h). Interrupts are IRQs, masked
 * by PSTATE.I (DAIF bit 7). */

#include <stdint.h>
#include <stdbool.h>

#define read_sysreg(reg) ({                                         \
    uint64_t __val;                                                 \
    __asm__ __volatile__ ("mrs %0, " #reg : "=r" (__val));          \
    __val;                                                          \
})

#define write_sysreg(val, reg)                                      \
    __asm__ __volatile__ ("msr " #reg ", %0" : : "r" ((uint64_t)(val)) : "memory")

static inline void arch_intr_enable(void) {
    __asm__ __volatile__ ("msr daifclr, #2" : : : "memory");
}

static inline void arch_intr_disable(void) {
    __asm__ __volatile__ ("msr daifset, #2" : : : "memory");
}

static inline bool arch_intr_enabled(void) {
    return !(read_sysreg(daif) & (1 << 7));
}

/* Called with interrupts off: sleep until one is pending, then enable
 * interrupts so it is taken. wfi wakes up on a pending IRQ even while
 * PSTATE.I masks it, so none can slip in unseen before the wfi. */
static inline void arch_idle(void) {
    __asm__ __volatile__ ("wfi; msr daifclr, #2" : : : "memory");
}

/* Stop for good, e.g. after a panic. */
static inline __attribute__((noreturn)) void arch_halt(void) {
    for (;;) {
        __asm__ __volatile__ ("msr daifset, #0xf; wfi");
    }
}

/* Order memory accesses against a device that reads memory itself (DMA). */
#define arch_dma_barrier() __asm__ __volatile__ ("dsb sy" : : : "memory")

/* [va, va + len) was just written with code (exec, fork): make the
 * instruction fetches see it. Clean the data cache lines to the point of
 * unification, then invalidate the instruction cache. */
static inline void arch_sync_icache(const void* va, uintptr_t len) {
    uintptr_t line = 4 << ((read_sysreg(ctr_el0) >> 16) & 0xf);    // DminLine
    uintptr_t p = (uintptr_t)va & ~(line - 1), end = (uintptr_t)va + len;
    for (; p < end; p += line) {
        __asm__ __volatile__ ("dc cvau, %0" : : "r" (p) : "memory");
    }
    __asm__ __volatile__ ("dsb ish; ic iallu; dsb ish; isb" : : : "memory");
}

#endif
