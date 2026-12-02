#ifndef MAY_ARCH_MMU_H
#define MAY_ARCH_MMU_H

/* aarch64 page tables (mmu.c); the generic interface is kernel/mmu.h. */

#include <kernel/mmu.h>
#include <kernel/boot_info.h>
#include <limine.h>

/* Build the kernel's page tables from Limine's memory map and the board's
 * devices (board_init first), switch to them, and fill in boot_info's
 * memory regions (boot only). The direct map uses Limine's HHDM offset, so
 * pointers into it stay valid. */
void mmu_init(struct limine_memmap_response* memmap);

#endif
