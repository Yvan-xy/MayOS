#ifndef MAY_ARCH_PAGING_H
#define MAY_ARCH_PAGING_H

/* i386 paging (arch/x86/paging.c); the interface is kernel/mmu.h.
 *
 * PDE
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

#include <kernel/mmu.h>

#define PG_P_0  0   // P flag of PDE or PTE
#define PG_P_1  1

#define PG_RW_R 0   // R/W attribute bit, Read/Execute
#define PG_RW_W 2   // R/W attribute bit, Read/Write/Execute
#define PG_US_S 0   // U/S attribute bit, system level
#define PG_US_U 4   // U/S attribute bit, user level

/* Set up the direct map of [0, mem_end) (boot only). */
void paging_init(paddr_t mem_end);

#endif
