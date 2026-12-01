#ifndef MAY_KERNEL_BOOT_INFO_H
#define MAY_KERNEL_BOOT_INFO_H

#include <stdint.h>

/* What the boot loader tells the kernel about the machine. boot/loader.s
 * fills it in and passes its physical address in ebx; a UEFI loader would
 * fill in the same structure. */
#define BOOT_INFO_MAGIC 0x544f4f42      // "BOOT"

struct boot_info {
    uint32_t magic;         // BOOT_INFO_MAGIC
    uint32_t mem_bytes;     // end of usable RAM
    uint32_t disk_count;    // hard disks found by the firmware
};

extern struct boot_info boot_info;  // the kernel's copy, see main()

#endif
