#ifndef MAYOS_USER_ARCH_TEST_H
#define MAYOS_USER_ARCH_TEST_H

/* Addresses systest (src/user/systest) probes on i386. */
#define TEST_KERNEL_ADDR        0xc0001500UL    // kernel code
#define TEST_UNMAPPED_ADDR      0x30000000UL    // nothing is mapped there
#define TEST_PAGE_TABLE_ADDR    0xc0101000UL    // a page table of the direct map
#define TEST_STACK_LIMIT        0xbf800000UL    // the stack may grow down to here
#define TEST_STACK_ADDR         0xbfffff00UL    // in the user stack page

/* The FP rounding mode, the x87 control word's RC: a piece of FP state
 * each process keeps for itself. 0 is to nearest (the default). */
#define TEST_ROUND_UP           2
#define TEST_ROUND_TO_ZERO      3

static inline unsigned test_fp_get_rounding(void) {
    unsigned short cw;
    __asm__ __volatile__ ("fnstcw %0" : "=m" (cw));
    return (cw >> 10) & 3;
}

static inline void test_fp_set_rounding(unsigned mode) {
    unsigned short cw;
    __asm__ __volatile__ ("fnstcw %0" : "=m" (cw));
    cw = (cw & ~0x0c00) | (mode << 10);
    __asm__ __volatile__ ("fldcw %0" : : "m" (cw));
}

/* An instruction only the kernel may run (cli needs IOPL 3 in ring 3). */
static inline void test_privileged_insn(void) {
    __asm__ __volatile__ ("cli");
}

/* The kernel's signal frame (src/arch/x86/signal.c), which sigreturn
 * reads at esp - 4. */
struct test_sigframe {
    uint32_t restorer, sig, blocked;
    uint32_t gs, fs, es, ds, edi, esi, ebp, esp, ebx, edx, ecx, eax;
    uint32_t int_no, err_code, eip, cs, eflags, useresp, ss;
    uint8_t fx[512];
};

/* sigreturn from a forged frame that resumes at target on stack sp; if
 * privileged, it also asks for ring 0 and IOPL 3, which the kernel must
 * not grant. Doesn't return. */
static inline void test_forged_sigreturn(struct test_sigframe* f, void (*target)(void),
                                         uintptr_t sp, int privileged, long nr) {
    unsigned i;
    for (i = 0; i < sizeof(*f); i++) {
        ((volatile char*)f)[i] = 0;
    }
    f->eip = (uintptr_t)target;
    f->useresp = sp;
    f->eflags = 0x202;
    f->fx[0] = 0x7f;                    // x87 control word 0x037f
    f->fx[1] = 0x03;
    f->fx[24] = 0x80;                   // MXCSR 0x1f80
    f->fx[25] = 0x1f;
    if (privileged) {
        f->cs = 0x08;                   // the kernel's code segment
        f->ss = 0x10;
        f->eflags |= 0x3000;            // IOPL 3
    }
    __asm__ __volatile__ ("movl %0, %%esp\n\t"
                          "int $0x80"
                          : : "r" ((uintptr_t)f + 4), "a" (nr) : "memory");
    __builtin_unreachable();
}

/* sigreturn with the stack pointer somewhere unmapped. Doesn't return. */
static inline void test_sigreturn_bad_stack(long nr) {
    __asm__ __volatile__ ("movl %0, %%esp\n\t"
                          "int $0x80"
                          : : "r" (TEST_UNMAPPED_ADDR), "a" (nr) : "memory");
    __builtin_unreachable();
}

#endif
