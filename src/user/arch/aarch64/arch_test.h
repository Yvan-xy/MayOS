#ifndef MAYOS_USER_ARCH_TEST_H
#define MAYOS_USER_ARCH_TEST_H

/* Addresses systest (src/user/systest) probes on aarch64. */
#define TEST_KERNEL_ADDR        0xffffffff80000000UL    // kernel code
#define TEST_UNMAPPED_ADDR      0x30000000UL            // nothing is mapped there
#define TEST_PAGE_TABLE_ADDR    0xffff000040000000UL    // RAM in the direct map (Limine puts it at 0xffff000000000000)
#define TEST_STACK_LIMIT        0x00007fffff800000UL    // the stack may grow down to here
#define TEST_STACK_ADDR         0x00007fffffffff00UL    // in the user stack

/* The FP rounding mode, FPCR.RMode: a piece of FP state each process
 * keeps for itself. 0 is to nearest (the default). */
#define TEST_ROUND_UP           1
#define TEST_ROUND_TO_ZERO      3

static inline unsigned test_fp_get_rounding(void) {
    unsigned long fpcr;
    __asm__ __volatile__ ("mrs %0, fpcr" : "=r" (fpcr));
    return (fpcr >> 22) & 3;
}

static inline void test_fp_set_rounding(unsigned mode) {
    unsigned long fpcr;
    __asm__ __volatile__ ("mrs %0, fpcr" : "=r" (fpcr));
    fpcr = (fpcr & ~(3UL << 22)) | ((unsigned long)mode << 22);
    __asm__ __volatile__ ("msr fpcr, %0" : : "r" (fpcr));
}

/* An instruction only the kernel may run. */
static inline void test_privileged_insn(void) {
    unsigned long v;
    __asm__ __volatile__ ("mrs %0, sctlr_el1" : "=r" (v));
}

/* The kernel's signal frame (src/arch/aarch64/signal.c), which sigreturn
 * reads at sp. */
struct test_sigframe {
    unsigned long x[31], sp, elr, spsr, orig_x0, unused;
    unsigned long blocked, unused2;
    unsigned long q[64], fpcr, fpsr;
} __attribute__((aligned(16)));

/* sigreturn from a forged frame that resumes at target on stack sp; if
 * privileged, it also asks for EL1 with interrupts masked, which the
 * kernel must not grant. Doesn't return. */
static inline void test_forged_sigreturn(struct test_sigframe* f, void (*target)(void),
                                         uintptr_t sp, int privileged, long nr) {
    unsigned i;
    for (i = 0; i < sizeof(*f); i++) {
        ((volatile char*)f)[i] = 0;
    }
    f->elr = (uintptr_t)target;
    f->sp = sp;
    if (privileged) {
        f->spsr = 0x3c5;                // EL1h, DAIF masked
    }
    register long x8 __asm__ ("x8") = nr;
    __asm__ __volatile__ ("mov sp, %0\n\t"
                          "svc #0"
                          : : "r" (f), "r" (x8) : "memory");
    __builtin_unreachable();
}

/* sigreturn with the stack pointer somewhere unmapped. Doesn't return. */
static inline void test_sigreturn_bad_stack(long nr) {
    register long x8 __asm__ ("x8") = nr;
    __asm__ __volatile__ ("mov sp, %0\n\t"
                          "svc #0"
                          : : "r" (TEST_UNMAPPED_ADDR), "r" (x8) : "memory");
    __builtin_unreachable();
}

#endif
