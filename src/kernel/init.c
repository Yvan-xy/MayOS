#include <fs/fs.h>
#include <system.h>
#include <fs/file.h>
#include <lib/debug.h>
#include <lib/printk.h>
#include <dev/tty.h>
#include <dev/block.h>
#include <dev/console.h>
#include <kernel/arch.h>
#include <kernel/init.h>
#include <kernel/memory.h>
#include <kernel/thread.h>
#include <kernel/boot_info.h>
#include <kernel/interrupt.h>


void init_all() {
    arch_init();
    mem_init();
    console_init();     // printk needs the console lock from here on
    uint32_t kernel_free, user_free;
    mem_stats(&kernel_free, &user_free);
    printk("memory: %d MB free (kernel %d KB, user %d KB)\n",
           (kernel_free + user_free) / (1024 * 1024 / PG_SIZE),
           kernel_free * (PG_SIZE / 1024), user_free * (PG_SIZE / 1024));
    thread_init();
    tty_init();
    block_init();
    open_intr();
    arch_init_devices();    // the timer, console input, disks
    filesys_init();

    printk("MayOS\n");
    printk(ANSI_CYAN "Loader kernel success!" ANSI_RESET "\n");
}

void print_logo() {
    char buf[512] = {0};
    int32_t fd = sys_open("/logo.txt", O_RDONLY);
    if (fd == -1) {
        return;
    }
    sys_read(fd, buf, sizeof(buf) - 1);
    sys_close(fd);
    printk("%s", buf);
}
