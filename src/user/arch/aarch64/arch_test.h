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

#endif
