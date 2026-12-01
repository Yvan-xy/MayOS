#ifndef MAY_ARCH_LAYOUT_H
#define MAY_ARCH_LAYOUT_H

/* The i386 memory map.
 *
 * Virtual:
 *   0x08048000 .. USER_SPACE_END   user space: program, then the heap (brk),
 *                                  then a guard page and the stack page
 *   0xc0000000 ..                  the kernel: the first 1 MB of physical
 *                                  memory (kernel image, boot stack, page
 *                                  bitmaps) and then the kernel heap
 *   0xffc00000 ..                  page tables, via the recursive mapping
 * Physical:
 *   0x100000                       the kernel's page directory and tables
 *                                  (boot/loader.s), pools start after them
 */

#define KERNEL_VIRT_BASE    0xc0000000      // physical low memory is mapped here
#define USER_SPACE_END      KERNEL_VIRT_BASE

#define USER_VADDR_START    0x08048000
#define USER_STACK_TOP      USER_SPACE_END
#define USER_STACK3_VADDR   (USER_STACK_TOP - 0x1000)   // the one stack page
/* The heap may grow up to here, leaving an unmapped guard page below the stack. */
#define USER_HEAP_LIMIT     (USER_STACK3_VADDR - 0x1000)

#define K_HEAP_START        0xc0100000      // kernel virtual pages are allocated from here
/* The boot stack starts at 0xc009f000 and the main thread's PCB at
 * 0xc009e000; the page allocator's bitmaps fit just below. */
#define MEM_BITMAP_BASE     0xc009a000
#define MEM_BITMAP_BYTES    0x4000

#define KERNEL_PGDIR_PHYS   0x100000        // the kernel's page directory

#endif
