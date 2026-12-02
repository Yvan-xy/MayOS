/* i386 entry from the BIOS boot loader (boot/loader.s): turn what the
 * loader found into the generic boot_info, then start the kernel. */
#include <system.h>
#include <lib/debug.h>
#include <dev/serial.h>
#include <arch/paging.h>
#include <kernel/boot_info.h>

/* What boot/loader.s passes (boot/include/boot.s). */
#define LOADER_INFO_MAGIC 0x544f4f42      // "BOOT"

struct loader_info {
    uint32_t magic;         // LOADER_INFO_MAGIC
    uint32_t mem_bytes;     // end of usable RAM
    uint32_t disk_count;    // hard disks found by the BIOS
};

struct boot_info boot_info;

/* Called by start.s with the physical address of the loader's info. The
 * loader maps the first 4 MB of physical memory at 0xc0000000. */
void x86_main(uint32_t loader_info_phys) {
    // keep a copy: the loader's memory isn't ours to keep
    struct loader_info info = *(struct loader_info*)phys_to_virt(loader_info_phys);

    serial_init();
    init_video();
    if (info.magic != LOADER_INFO_MAGIC) {
        PANIC("x86_main: the boot loader passed no boot info");
    }

    paddr_t mem_end = info.mem_bytes & ~(PG_SIZE - 1);
    if (mem_end > PHYS_MAP_MAX) {
        mem_end = PHYS_MAP_MAX;     // more than the direct map holds
    }
    paging_init(mem_end);

    boot_info.mem_region_count = 1;
    boot_info.mem_regions[0].base = FIRST_FREE_PHYS;
    boot_info.mem_regions[0].len = mem_end - FIRST_FREE_PHYS;
    boot_info.disk_count = info.disk_count;

    kernel_main();
}
