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

#endif
