#ifndef MAYOS_USER_ARCH_TEST_H
#define MAYOS_USER_ARCH_TEST_H

/* Addresses systest (src/user/systest) probes on i386. */
#define TEST_KERNEL_ADDR        0xc0001500UL    // kernel code
#define TEST_UNMAPPED_ADDR      0x30000000UL    // nothing is mapped there
#define TEST_PAGE_TABLE_ADDR    0xc0101000UL    // a page table of the direct map
#define TEST_STACK_ADDR         0xbfffff00UL    // in the user stack page

#endif
