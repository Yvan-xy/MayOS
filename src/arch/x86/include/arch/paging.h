#ifndef MAY_ARCH_PAGING_H
#define MAY_ARCH_PAGING_H

/* i386 paging (arch/x86/paging.c). */

#include <stdint.h>
#include <stdbool.h>
#include <arch/layout.h>

struct task_struct;

/* PDE
 *  31                 12 11  9  8   7   6   5    4     3     2   1    0
 *  +--------------------------------------------------------------------+
 *  | Page Table Address | AVL | G | 0 | D | A | PCD | PWT | US | RW | P |
 *  +--------------------------------------------------------------------+
 *
 * PTE
 *  31                 12  11~9  8    7    6   5    4     3     2   1    0
 *  +----------------------------------------------------------------------+
 *  | Page Table Address | AVL | G | PAT | D | A | PCD | PWT | US | RW | P |
 *  +----------------------------------------------------------------------+
 */

#define PG_P_0  0   // P flag of PDE or PTE
#define PG_P_1  1

#define PG_RW_R 0   // R/W attribute bit, Read/Execute
#define PG_RW_W 2   // R/W attribute bit, Read/Write/Execute
#define PG_US_S 0   // U/S attribute bit, system level
#define PG_US_U 4   // U/S attribute bit, user level


#define PDE_MASK 0xffc00000     // 31 ~ 22 bits, PDE index
#define PTE_MASK 0x003ff000     // 21 ~ 12 bits, PTE index

#define PDE_IDX(addr)   ((addr & PDE_MASK) >> 22)   // Get highest 10 bits as PDE index
#define PTE_IDX(addr)   ((addr & PTE_MASK) >> 12)   // Get middle 10 bits as PTE index

// entries of the active address space
uint32_t* pte_ptr(uint32_t vaddr);
uint32_t* pde_ptr(uint32_t vaddr);

// map / unmap one page in the active address space
bool page_table_add(void* vaddr, void* page_phyaddr);
void page_table_pte_remove(uint32_t vaddr);
uint32_t addr_v2p(uint32_t vaddr);
bool page_mapped(uint32_t vaddr);
bool user_page_ok(uint32_t vaddr);      // mapped and accessible from ring 3

// address spaces
uint32_t* create_page_dir(void);        // a new one, sharing the kernel's mappings
void page_dir_activate(struct task_struct* pthread);
void process_activate(struct task_struct* pthread);     // address space + kernel stack (TSS)
void release_user_memory(struct task_struct* release_thread);

#endif
