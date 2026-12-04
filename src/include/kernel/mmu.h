#ifndef MAY_KERNEL_MMU_H
#define MAY_KERNEL_MMU_H

/* What the generic kernel needs from an architecture's MMU code
 * (src/arch/<arch>/). The arch's <arch/layout.h> defines:
 *
 *   PG_SIZE              the page size (4096 everywhere so far)
 *   KSTACK_SIZE          a thread's PCB and kernel stack: a power-of-two
 *                        number of pages, aligned to its size
 *   PHYS_MAP_BASE        where physical memory starts in the direct map:
 *                        usable RAM at physical address p is mapped, for
 *                        the kernel only, at PHYS_MAP_BASE + p in every
 *                        address space. May be a variable set at boot.
 *   virt_to_phys(v)      the physical address of a kernel address
 *                        (direct map or kernel image)
 *   USER_VADDR_START     lowest address a program may be loaded at
 *   USER_STACK_BOTTOM    the user stack: [USER_STACK_BOTTOM, USER_STACK_TOP),
 *   USER_STACK_TOP       mapped by exec
 *   USER_STACK_LIMIT     ... and it grows down to here, a page at a time,
 *                        as the program touches it
 *   USER_HEAP_LIMIT      brk may not go past this (leaves a guard page)
 *   USER_SPACE_END       user space is [0, USER_SPACE_END)
 */

#include <stdint.h>
#include <stdbool.h>

typedef uintptr_t paddr_t;      // a physical address

#include <arch/layout.h>

struct task_struct;

static inline void* phys_to_virt(paddr_t pa) {
    return (void*)(pa + PHYS_MAP_BASE);
}

/* An address space: its top-level page table, a kernel page reached
 * through the direct map. Only the user half differs between address
 * spaces; the kernel half is shared and never changes after boot.
 * A task with pgdir == NULL is a kernel thread: it has no user space. */
typedef struct pgd pgd_t;

pgd_t* arch_pgd_create(void);               // empty user space; NULL if out of memory
void   arch_pgd_free_user(pgd_t* pgd);      // free the user page tables (not the pages they map)
void   arch_pgd_destroy(pgd_t* pgd);        // free_user + the top-level table

/* User mappings. The program may always read and execute its pages, and
 * write the UPAGE_WRITE ones. A UPAGE_COW page is a copy-on-write one:
 * read-only, and shared since a fork; writing to it faults, and the fault
 * gives the writer its own copy (kernel/memory.c). Page tables come from
 * the kernel pool; the frames are the caller's. */
#define UPAGE_WRITE 0x1
#define UPAGE_COW   0x2

bool    arch_map_user_page(pgd_t* pgd, uintptr_t va, paddr_t pa, unsigned flags);   // false: no memory for a page table
paddr_t arch_unmap_user_page(pgd_t* pgd, uintptr_t va);   // the frame that was mapped, 0 if none
paddr_t arch_user_page(pgd_t* pgd, uintptr_t va, unsigned* flags);   // the frame at va, 0 if none; flags may be NULL
void    arch_set_user_page_flags(pgd_t* pgd, uintptr_t va, unsigned flags);     // of a mapped page

/* Call fn for every mapped user page, in address order, until it returns
 * false; fn may unmap the page it is given or change its flags. Returns
 * false if fn did. */
typedef bool user_page_fn(uintptr_t va, paddr_t pa, unsigned flags, void* arg);
bool arch_walk_user_pages(pgd_t* pgd, user_page_fn* fn, void* arg);

/* Switch to next's address space (the kernel's if it has none) and do
 * whatever else the CPU needs to run it, e.g. its kernel stack for traps. */
void arch_switch_mm(struct task_struct* next);

#endif
