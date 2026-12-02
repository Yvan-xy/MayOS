#ifndef MAYOS_USER_ARCH_TEST_H
#define MAYOS_USER_ARCH_TEST_H

/* Addresses systest (src/user/systest) probes on aarch64. */
#define TEST_KERNEL_ADDR        0xffffffff80000000UL    // kernel code
#define TEST_UNMAPPED_ADDR      0x30000000UL            // nothing is mapped there
#define TEST_PAGE_TABLE_ADDR    0xffff000040000000UL    // RAM in the direct map (Limine puts it at 0xffff000000000000)
#define TEST_STACK_ADDR         0x00007fffffffff00UL    // in the user stack

#endif
