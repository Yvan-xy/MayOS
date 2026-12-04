#ifndef MAY_ARCH_LAYOUT_H
#define MAY_ARCH_LAYOUT_H

/* The i386 memory map (see kernel/mmu.h for what each arch defines).
 *
 * Virtual:
 *   0x08048000 .. 0xc0000000   user space: program, then the heap (brk),
 *                              then a guard page and the stack (up to 8 MB)
 *   0xc0000000 .. 0xffc00000   the direct map: physical memory from 0, up to
 *                              PHYS_MAP_MAX. The kernel image is in it (it
 *                              is loaded at physical 0x1500).
 * Physical:
 *   0 .. 1 MB                  kernel image (with the boot stack), BIOS
 *   0x100000                   the kernel's page directory, then the 255
 *                              page tables of the direct map
 *   2 MB ..                    usable RAM, managed by kernel/memory.c
 */

#define PG_SIZE             4096
#define KSTACK_SIZE         (2 * PG_SIZE)   // PCB at the bottom, stack above (start.s too)

#define KERNEL_VIRT_BASE    0xc0000000
#define PHYS_MAP_BASE       KERNEL_VIRT_BASE
#define PHYS_MAP_MAX        0x3fc00000      // 255 page tables of 4 MB each
#define virt_to_phys(v)     ((uintptr_t)(v) - PHYS_MAP_BASE)

#define USER_SPACE_END      KERNEL_VIRT_BASE
#define USER_VADDR_START    0x08048000
#define USER_STACK_TOP      USER_SPACE_END
#define USER_STACK_BOTTOM   (USER_STACK_TOP - PG_SIZE)     // one page to start with
#define USER_STACK_LIMIT    (USER_STACK_TOP - 0x800000)    // grows to 8 MB
/* The heap may grow up to here, leaving an unmapped guard page below the stack. */
#define USER_HEAP_LIMIT     (USER_STACK_LIMIT - PG_SIZE)

#define KERNEL_PGDIR_PHYS   0x100000        // the kernel's page directory
#define KERNEL_PT_PHYS      0x101000        // page tables for PDEs 768..1022
#define FIRST_FREE_PHYS     0x200000        // RAM from here on is usable

#endif
