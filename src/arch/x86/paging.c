/* i386 paging: two-level page tables (kernel/mmu.h's interface).
 *
 * The kernel half of every page directory (PDEs 768..1022) points at the
 * same 255 page tables, which map physical memory at 0xc0000000 and are
 * filled in once at boot (paging_init). Page tables are reached through
 * that direct map, so any address space can be edited without switching
 * to it.
 */
#include <system.h>
#include <lib/debug.h>
#include <arch/gdt.h>
#include <arch/paging.h>
#include <kernel/memory.h>
#include <kernel/thread.h>

#define KERNEL_PDE_FIRST    768     // PDE of 0xc0000000
#define KERNEL_PDE_COUNT    255     // 768..1022; 1023 stays unused
#define USER_PDE_COUNT      KERNEL_PDE_FIRST
#define ENTRIES             1024
#define FRAME(e)            ((e) & 0xfffff000)

#define PG_COW              (1 << 9)    // an AVL bit: a copy-on-write page
#define CR0_WP              (1 << 16)   // ring 0 honours read-only pages too

#define PDE_IDX(va)         ((va) >> 22)
#define PTE_IDX(va)         (((va) >> 12) & 0x3ff)

static uint32_t* kernel_pgdir(void) {
    return phys_to_virt(KERNEL_PGDIR_PHYS);
}

/* Map physical memory [0, mem_end) at 0xc0000000 for the kernel, and drop
 * what the loader needed: the identity mapping and the recursive PDE. The
 * loader maps the first 4 MB, which hold the page directory and the page
 * tables written here. */
void paging_init(paddr_t mem_end) {
    uint32_t* pd = kernel_pgdir();
    uint32_t* pt = phys_to_virt(KERNEL_PT_PHYS);
    uint32_t i;
    for (i = 0; i < KERNEL_PDE_COUNT * ENTRIES; i++) {
        paddr_t pa = (paddr_t)i * PG_SIZE;
        pt[i] = pa < mem_end ? pa | PG_US_S | PG_RW_W | PG_P_1 : 0;
    }
    for (i = 0; i < KERNEL_PDE_COUNT; i++) {
        pd[KERNEL_PDE_FIRST + i] = (KERNEL_PT_PHYS + i * PG_SIZE) | PG_US_S | PG_RW_W | PG_P_1;
    }
    for (i = 0; i < USER_PDE_COUNT; i++) {
        pd[i] = 0;
    }
    pd[ENTRIES - 1] = 0;
    __asm__ __volatile__ ("movl %0, %%cr3" : : "r" (KERNEL_PGDIR_PHYS) : "memory");

    /* Without WP the kernel could write to a copy-on-write page and change
     * it for every process sharing it: a kernel bug, but a silent one. */
    uint32_t cr0;
    __asm__ __volatile__ ("movl %%cr0, %0" : "=r" (cr0));
    __asm__ __volatile__ ("movl %0, %%cr0" : : "r" (cr0 | CR0_WP));
}

static uint32_t pte_bits(unsigned flags) {
    return PG_US_U | PG_P_1 | ((flags & UPAGE_WRITE) ? PG_RW_W : 0)
           | ((flags & UPAGE_COW) ? PG_COW : 0);
}

static unsigned pte_flags(uint32_t pte) {
    return ((pte & PG_RW_W) ? UPAGE_WRITE : 0) | ((pte & PG_COW) ? UPAGE_COW : 0);
}

pgd_t* arch_pgd_create(void) {
    uint32_t* pd = get_kernel_pages(1);
    if (pd == NULL) {
        return NULL;
    }
    memcpy(pd + KERNEL_PDE_FIRST, kernel_pgdir() + KERNEL_PDE_FIRST,
           KERNEL_PDE_COUNT * sizeof(uint32_t));
    return (pgd_t*)pd;
}

static bool pgd_active(pgd_t* pgd) {
    uint32_t cr3;
    __asm__ __volatile__ ("movl %%cr3, %0" : "=r" (cr3));
    return cr3 == virt_to_phys(pgd);
}

void arch_pgd_free_user(pgd_t* pgd) {
    uint32_t* pd = (uint32_t*)pgd;
    uint32_t i;
    for (i = 0; i < USER_PDE_COUNT; i++) {
        if (pd[i] & PG_P_1) {
            free_frame(FRAME(pd[i]));
            pd[i] = 0;
        }
    }
    if (pgd_active(pgd)) {   // flush the TLB
        __asm__ __volatile__ ("movl %0, %%cr3" : : "r" (virt_to_phys(pgd)) : "memory");
    }
}

void arch_pgd_destroy(pgd_t* pgd) {
    ASSERT(!pgd_active(pgd));
    arch_pgd_free_user(pgd);
    free_kernel_pages(pgd, 1);
}

/* The PTE of va, or NULL if its page table doesn't exist. */
static uint32_t* pte_of(pgd_t* pgd, uintptr_t va) {
    uint32_t pde = ((uint32_t*)pgd)[PDE_IDX(va)];
    if (!(pde & PG_P_1)) {
        return NULL;
    }
    return (uint32_t*)phys_to_virt(FRAME(pde)) + PTE_IDX(va);
}

bool arch_map_user_page(pgd_t* pgd, uintptr_t va, paddr_t pa, unsigned flags) {
    ASSERT(va < USER_SPACE_END && va % PG_SIZE == 0 && pa % PG_SIZE == 0);
    uint32_t* pde = (uint32_t*)pgd + PDE_IDX(va);
    if (!(*pde & PG_P_1)) {
        paddr_t table = alloc_frame(PF_KERNEL);     // zeroed
        if (table == 0) {
            return false;
        }
        *pde = table | PG_US_U | PG_RW_W | PG_P_1;
    }
    uint32_t* pte = pte_of(pgd, va);
    if (*pte & PG_P_1) {
        PANIC("arch_map_user_page: already mapped");
    }
    *pte = pa | pte_bits(flags);
    return true;
}

paddr_t arch_unmap_user_page(pgd_t* pgd, uintptr_t va) {
    uint32_t* pte = pte_of(pgd, va);
    if (pte == NULL || !(*pte & PG_P_1)) {
        return 0;
    }
    paddr_t pa = FRAME(*pte);
    *pte = 0;
    /* invlpg flushes va from the TLB of the active address space; for any
     * other one there's nothing cached. */
    if (pgd_active(pgd)) {
        __asm__ __volatile__ ("invlpg (%0)" : : "r" (va) : "memory");
    }
    return pa;
}

paddr_t arch_user_page(pgd_t* pgd, uintptr_t va, unsigned* flags) {
    if (va >= USER_SPACE_END) {
        return 0;
    }
    uint32_t* pte = pte_of(pgd, va);
    if (pte == NULL || !(*pte & PG_P_1)) {
        return 0;
    }
    if (flags != NULL) {
        *flags = pte_flags(*pte);
    }
    return FRAME(*pte);
}

void arch_set_user_page_flags(pgd_t* pgd, uintptr_t va, unsigned flags) {
    uint32_t* pte = pte_of(pgd, va);
    ASSERT(pte != NULL && (*pte & PG_P_1));
    *pte = FRAME(*pte) | pte_bits(flags);
    if (pgd_active(pgd)) {
        __asm__ __volatile__ ("invlpg (%0)" : : "r" (va) : "memory");
    }
}

bool arch_walk_user_pages(pgd_t* pgd, user_page_fn* fn, void* arg) {
    uint32_t* pd = (uint32_t*)pgd;
    uint32_t i, j;
    for (i = 0; i < USER_PDE_COUNT; i++) {
        if (!(pd[i] & PG_P_1)) {
            continue;
        }
        uint32_t* pt = phys_to_virt(FRAME(pd[i]));
        for (j = 0; j < ENTRIES; j++) {
            if ((pt[j] & PG_P_1)
                    && !fn((i << 22) | (j << 12), FRAME(pt[j]), pte_flags(pt[j]), arg)) {
                return false;
            }
        }
    }
    return true;
}

void arch_switch_mm(struct task_struct* next) {
    paddr_t pd = next->pgdir != NULL ? virt_to_phys(next->pgdir) : KERNEL_PGDIR_PHYS;
    __asm__ __volatile__ ("movl %0, %%cr3" : : "r" (pd) : "memory");
    if (next->pgdir != NULL) {
        update_tss_esp(next);   // where traps from ring 3 put their frame
    }
}
