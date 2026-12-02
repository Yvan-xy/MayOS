#include <fs/fs.h>
#include <system.h>
#include <fs/file.h>
#include <lib/exec.h>
#include <lib/debug.h>
#include <lib/printk.h>
#include <dev/serial.h>
#include <dev/console.h>
#include <arch/idt.h>
#include <arch/gdt.h>
#include <kernel/boot_info.h>
#include <kernel/fork.h>
#include <kernel/exit.h>
#include <kernel/thread.h>
#include <kernel/interrupt.h>


void init_all() {
    gdt_init();
    idt_install();
    mem_init();
    console_init();     // printk needs the console lock from here on
    uint32_t kernel_free, user_free;
    mem_stats(&kernel_free, &user_free);
    printk("memory: %d MB free (kernel %d KB, user %d KB), disks: %d\n",
           (kernel_free + user_free) / (1024 * 1024 / PG_SIZE),
           kernel_free * (PG_SIZE / 1024), user_free * (PG_SIZE / 1024), boot_info.disk_count);
    thread_init();
    open_intr();
    ide_init(boot_info.disk_count);
    filesys_init();

    printk("MayOS\n");
    settextcolor(CYAN, BLACK);
    printk("Loader kernel success!\n");
    settextcolor(WHITE, BLACK);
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
