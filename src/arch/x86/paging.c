/* i386 paging: two-level page tables, reached through the recursive mapping
 * (the last page-directory entry points at the page directory itself, so the
 * active page directory is at 0xfffff000 and its page tables start at
 * 0xffc00000). Everything that knows the page-table format lives here.
 */
#include <system.h>
#include <lib/debug.h>
#include <arch/gdt.h>
#include <arch/paging.h>
#include <dev/console.h>
#include <kernel/memory.h>
#include <kernel/thread.h>

#define PG_SIZE 4096

/* Get vaddr's PTE address. */
uint32_t* pte_ptr(uint32_t vaddr) {
    uint32_t* pte = (uint32_t*)(0xffc00000 + ((vaddr & 0xffc00000) >> 10) + \
                                PTE_IDX(vaddr) * 4);
    return pte;
}

/* Get vaddr's PDE address. */
uint32_t* pde_ptr(uint32_t vaddr) {
    uint32_t* pde = (uint32_t*)((0xfffff000) + PDE_IDX(vaddr) * 4);
    return pde;
}

/* Map vaddr to page_phyaddr in the current page directory, creating the page
 * table if needed. Returns false if no page for the page table was left. */
bool page_table_add(void* _vaddr, void* _page_phyaddr) {
    uint32_t vaddr = (uint32_t)_vaddr;
    uint32_t page_phyaddr = (uint32_t)_page_phyaddr;
    uint32_t* pte = pte_ptr(vaddr);
    uint32_t* pde = pde_ptr(vaddr);
    // only user space is reachable from ring 3
    uint32_t us = vaddr < USER_SPACE_END ? PG_US_U : PG_US_S;

    if (!(*pde & PG_P_1)) {    // create PDE if not exist
        uint32_t pde_phyaddr = alloc_page_table_frame();
        if (pde_phyaddr == 0) {
            return false;
        }

        *pde = (pde_phyaddr | us | PG_RW_W | PG_P_1);

        /* Clear the new page table through the recursive mapping */
        memset((void*)((uint32_t)pte & 0xfffff000), 0, PG_SIZE);
    }

    /* The PTE should not exist. */
    if (*pte & PG_P_1) {
        PANIC("page_table_add: PTE repeat!");
    }
    *pte = (page_phyaddr | us | PG_RW_W | PG_P_1);
    return true;
}

/* Map the virtual address to the physical address. */
uint32_t addr_v2p(uint32_t vaddr) {
    /* Get the PTE address. */
    uint32_t* pte = pte_ptr(vaddr);

    /* Clear the attribute bits and add the low 12 bits. */
    return((*pte & 0xfffff000) + (vaddr & 0x00000fff));
}

/* Remove the page table entry */
void page_table_pte_remove(uint32_t vaddr) {
    uint32_t* pte = pte_ptr(vaddr);
    *pte &= ~PG_P_1;        // clear the pte's P bit
    /* invlpg takes the page as a memory operand: "(%0)" names the page at
     * vaddr. The old `"m" (vaddr)` flushed the page holding the local
     * variable instead, so freed pages stayed reachable through the TLB. */
    __asm__ __volatile__ ("invlpg (%0)" : : "r" (vaddr) : "memory");  // update tlb
}

bool page_mapped(uint32_t vaddr) {
    // only look at the PTE once its page table is known to exist
    return (*pde_ptr(vaddr) & PG_P_1) && (*pte_ptr(vaddr) & PG_P_1);
}

// the page at vaddr is mapped in the current address space, for ring 3
bool user_page_ok(uint32_t vaddr) {
    uint32_t pde = *pde_ptr(vaddr);
    if (!(pde & PG_P_1) || !(pde & PG_US_U)) {
        return false;
    }
    uint32_t pte = *pte_ptr(vaddr);
    return (pte & PG_P_1) && (pte & PG_US_U);
}

void page_dir_activate(struct task_struct* pthread) {
    uint32_t phyaddr = KERNEL_PGDIR_PHYS;
    if (pthread->pgdir != NULL) {
        phyaddr = addr_v2p((uint32_t)pthread->pgdir);
    }

    __asm__ __volatile__ ("movl %0, %%cr3" : : "r" (phyaddr) : "memory");
}

void process_activate(struct task_struct* pthread) {
    ASSERT(pthread != NULL);
    page_dir_activate(pthread);
    if (pthread->pgdir) {
        update_tss_esp(pthread);
    }
}

uint32_t* create_page_dir(void) {
    uint32_t* page_dir_vaddr = get_kernel_pages(1);
    if (page_dir_vaddr == NULL) {
        console_put_str("create_page_dir: get_kernel_page failed!\n");
        return NULL;
    }

    /*  page_dir_vaddr + 0x300*4 --------> 768th in kernel page dir table */
    memcpy((uint32_t*)((uint32_t)page_dir_vaddr + 0x300*4), \
           (uint32_t*)(0xfffff000 + 0x300*4), 1024);

    // page dir address store in the last entry of table.
    // update dir table address as new page dir physical address
    uint32_t new_page_phy_addr = addr_v2p((uint32_t)page_dir_vaddr);
    // supervisor-only: through this entry the page tables are mapped
    page_dir_vaddr[1023] = new_page_phy_addr | PG_US_S | PG_RW_W | PG_P_1;
    return page_dir_vaddr;
}

/* Free a process's user memory:
 *  1. the physical pages its user page tables map
 *  2. the user page tables themselves
 *  3. its user vaddr bitmap
 * Its page directory must be the active one: PTEs are reached through the
 * recursive mapping of the current page directory. The page directory page
 * itself is freed by thread_exit.
 */
void release_user_memory(struct task_struct* release_thread) {
    uint32_t* pgdir_vaddr = release_thread->pgdir;
    uint16_t user_pde_nr = 768, pde_idx = 0;
    uint32_t pde = 0;
    uint32_t* v_pde_ptr = NULL;     // v stand for var

    uint16_t user_pte_nr = 1024, pte_idx = 0;
    uint32_t pte = 0;
    uint32_t* v_pte_ptr = NULL;

    /* Record the physic address to which the first pte points. */
    uint32_t* first_pte_vaddr_in_pde = NULL;
    uint32_t pg_phy_addr = 0;

    /* Collect page frame. */
    while (pde_idx < user_pde_nr) {
        v_pde_ptr = pgdir_vaddr + pde_idx;
        pde = *v_pde_ptr;
        if (pde & 0x00000001) {
            // if p bit of the pde, then it may have pte.
            first_pte_vaddr_in_pde = pte_ptr(pde_idx * 0x400000);   // 4MB
            pte_idx = 0;
            while (pte_idx < user_pte_nr) {
                v_pte_ptr = first_pte_vaddr_in_pde + pte_idx;
                pte = *v_pte_ptr;
                if (pte & 0x00000001) {
                    /* Clear the physic bitmap. */
                    pg_phy_addr = pte & 0xfffff000;
                    free_a_phy_page(pg_phy_addr);
                }
                pte_idx++;
            }
            /* clear pde physic bitmap. */
            pg_phy_addr = pde & 0xfffff000;
            free_a_phy_page(pg_phy_addr);
        }
        pde_idx++;
    }

    /* Collect the virtual memory pool's physical memory. Round up, like
     * create_user_vaddr_bitmap does when it allocates the bitmap. */
    uint32_t bitmap_pg_cnt = DIV_ROUND_UP(
        release_thread->userprog_vaddr.vaddr_bitmap.bitmap_bytes_len, PG_SIZE);
    uint8_t* user_vaddr_pool_bitmap =
        release_thread->userprog_vaddr.vaddr_bitmap.bits;
    mfree_page(PF_KERNEL, user_vaddr_pool_bitmap, bitmap_pg_cnt);
}
