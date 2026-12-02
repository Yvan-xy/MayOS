#ifndef MAY_ARCH_CPU_H
#define MAY_ARCH_CPU_H

/* i386 versions of the small CPU operations the generic kernel uses
 * (see kernel/interrupt.h and kernel/arch.h). */

#include <stdint.h>
#include <stdbool.h>

#define EFLAGS_IF 0x200

static inline void arch_intr_enable(void) {
    __asm__ __volatile__ ("sti" : : : "memory");
}

static inline void arch_intr_disable(void) {
    __asm__ __volatile__ ("cli" : : : "memory");
}

static inline bool arch_intr_enabled(void) {
    uint32_t eflags;
    __asm__ __volatile__ ("pushfl; popl %0" : "=g" (eflags));
    return eflags & EFLAGS_IF;
}

/* Called with interrupts off: enable them and sleep until the next one
 * (sti delays interrupts by one instruction, so none can slip in before
 * hlt). */
static inline void arch_idle(void) {
    __asm__ __volatile__ ("sti; hlt" : : : "memory");
}

/* Stop for good, e.g. after a panic. */
static inline __attribute__((noreturn)) void arch_halt(void) {
    for (;;) {
        __asm__ __volatile__ ("cli; hlt");
    }
}

/* Order memory accesses against a device that reads memory itself (DMA).
 * x86 keeps stores in order, so the compiler is all there is to stop. */
#define arch_dma_barrier() __asm__ __volatile__ ("" : : : "memory")

/* Code was just written to memory: x86 keeps its caches coherent. */
static inline void arch_sync_icache(const void* va, uintptr_t len) {
    (void)va;
    (void)len;
}

#endif
