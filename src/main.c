#include <system.h>
#include <lib/debug.h>
#include <kernel/init.h>
#include <kernel/thread.h>
#include <kernel/boot_info.h>
#include <arch/layout.h>


struct boot_info boot_info;

/* Called by start.s with the physical address of the loader's boot_info. */
void kernel_main(uint32_t boot_info_phys) {
    // keep a copy: the loader's memory isn't ours to keep
    boot_info = *(struct boot_info*)(uintptr_t)(KERNEL_VIRT_BASE + boot_info_phys);

    init_all();

    cls();
    print_logo();

    /* Only now let init run: it starts the shell, which needs the
     * filesystem and prints its own prompt. */
    thread_start_init();
    thread_exit(running_thread(), true);
}
