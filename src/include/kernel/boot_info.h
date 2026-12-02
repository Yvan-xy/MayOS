#ifndef MAY_KERNEL_BOOT_INFO_H
#define MAY_KERNEL_BOOT_INFO_H

#include <stdint.h>

/* What the architecture's boot code tells the generic kernel about the
 * machine, filled in before kernel_main(). */

#define BOOT_MAX_MEM_REGIONS 32

struct mem_region {
    uintptr_t base;
    uintptr_t len;
};

struct boot_info {
    /* RAM the kernel may use: page aligned, sorted, not overlapping, inside
     * the direct map, and not holding anything still needed (kernel image,
     * boot page tables, ...). */
    uint32_t mem_region_count;
    struct mem_region mem_regions[BOOT_MAX_MEM_REGIONS];

    uint32_t disk_count;    // hard disks the PC BIOS found; 0 elsewhere
};

extern struct boot_info boot_info;

/* Called by the arch's entry code once boot_info is filled in and the
 * direct map is set up. Never returns. */
void kernel_main(void) __attribute__((noreturn));

#endif
