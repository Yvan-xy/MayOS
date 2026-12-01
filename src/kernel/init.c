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
#include <kernel/fork.h>
#include <kernel/exit.h>
#include <kernel/thread.h>
#include <kernel/interrupt.h>


void init_all() {
    serial_init();
    init_video();
    idt_install();
    mem_init();
    console_init();
    thread_init();
    tss_init();
    open_intr();
    ide_init();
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
