#include <fs/fs.h>
#include <system.h>
#include <fs/file.h>
#include <lib/exec.h>
#include <lib/debug.h>
#include <lib/printk.h>
#include <dev/serial.h>
#include <dev/console.h>
#include <kernel/idt.h>
#include <kernel/tss.h>
#include <kernel/boot_info.h>
#include <kernel/fork.h>
#include <kernel/exit.h>
#include <kernel/thread.h>
#include <kernel/interrupt.h>


void init_all() {
    serial_init();
    init_video();
    if (boot_info.magic != BOOT_INFO_MAGIC) {
        PANIC("init_all: the boot loader passed no boot_info");
    }
    gdt_init();
    idt_install();
    mem_init(boot_info.mem_bytes);
    console_init();     // printk needs the console lock from here on
    printk("memory: %d MB, disks: %d\n", boot_info.mem_bytes >> 20, boot_info.disk_count);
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
