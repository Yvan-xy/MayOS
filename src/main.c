#include <system.h>
#include <lib/debug.h>
#include <kernel/init.h>
#include <kernel/thread.h>
#include <kernel/boot_info.h>

/* The generic kernel starts here, called by the arch's entry code once
 * boot_info is filled in (src/arch/<arch>/). */
void kernel_main(void) {
    init_all();

    cls();
    print_logo();

    /* Only now let init run: it starts the shell, which needs the
     * filesystem and prints its own prompt. */
    thread_start_init();
    thread_exit(running_thread(), true);
    PANIC("kernel_main: the main thread was scheduled after exiting");
}
