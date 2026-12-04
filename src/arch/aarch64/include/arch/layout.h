#ifndef MAY_ARCH_LAYOUT_H
#define MAY_ARCH_LAYOUT_H

/* The aarch64 memory map (see kernel/mmu.h for what each arch defines).
 * 4 KB pages, 48-bit virtual addresses: TTBR0 maps user space, TTBR1 the
 * kernel half, shared by every process.
 *
 *   0x400000 .. 0x0000800000000000       user space: program, heap (brk),
 *                                        a guard page, the stack (up to 8 MB)
 *   PHYS_MAP_BASE (Limine's HHDM)        the direct map of RAM, plus the
 *                                        devices' registers at the same
 *                                        offset from their physical address
 *   0xffffffff80000000                   the kernel image (kernel.ld)
 */

#define PG_SIZE             4096
#define KSTACK_SIZE         (4 * PG_SIZE)   // PCB at the bottom, stack above (entry.S too)

#ifndef __ASSEMBLER__
#include <stdint.h>

#define KERNEL_VIRT_BASE    0xffffffff80000000UL

/* Set in setup.c from Limine's responses. */
extern uintptr_t phys_map_base;
extern uintptr_t kernel_phys_base;

#define PHYS_MAP_BASE       phys_map_base

static inline uintptr_t aarch64_virt_to_phys(uintptr_t va) {
    if (va >= KERNEL_VIRT_BASE) {
        return va - KERNEL_VIRT_BASE + kernel_phys_base;
    }
    return va - phys_map_base;
}
#define virt_to_phys(v)     aarch64_virt_to_phys((uintptr_t)(v))

#define USER_SPACE_END      0x0000800000000000UL
#define USER_VADDR_START    0x400000UL
#define USER_STACK_TOP      USER_SPACE_END
#define USER_STACK_BOTTOM   (USER_STACK_TOP - 4 * PG_SIZE)     // 16 KB to start with
#define USER_STACK_LIMIT    (USER_STACK_TOP - 0x800000UL)      // grows to 8 MB
/* The heap may grow up to here, leaving an unmapped guard page below the stack. */
#define USER_HEAP_LIMIT     (USER_STACK_LIMIT - PG_SIZE)

#endif /* __ASSEMBLER__ */
#endif
