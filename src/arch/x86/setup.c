/* i386 entry from the BIOS boot loader (arch/x86/boot/loader.s): turn what the
 * loader found into the generic boot_info, then start the kernel. Also the
 * arch's start-up hooks (kernel/arch.h). */
#include <system.h>
#include <lib/debug.h>
#include <dev/pc.h>
#include <dev/ide.h>
#include <arch/gdt.h>
#include <arch/idt.h>
#include <arch/paging.h>
#include <kernel/arch.h>
#include <kernel/boot_info.h>

/* What boot/loader.s passes (boot/include/boot.s, both under arch/x86). */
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

    uart8250_init();    // console outputs, so a panic from here on is seen
    vga_init();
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

#define CR0_MP          (1 << 1)    // wait/fwait honour TS
#define CR0_EM          (1 << 2)    // no x87: emulate (trap) it
#define CR0_TS          (1 << 3)    // task switched: trap FPU use
#define CR0_NE          (1 << 5)    // x87 errors as #MF, not the PIC's IRQ13
#define CR4_OSFXSR      (1 << 9)    // fxsave/fxrstor and SSE
#define CR4_OSXMMEXCPT  (1 << 10)   // SSE errors as #XM
#define CPUID_FXSR      (1 << 24)
#define CPUID_SSE       (1 << 25)

/* User programs may use the x87 and SSE: switch_to saves their state with
 * fxsave (the kernel itself doesn't touch them). */
static void fpu_init(void) {
    uint32_t eax = 1, ebx, ecx, edx;
    __asm__ __volatile__ ("cpuid" : "+a" (eax), "=b" (ebx), "=c" (ecx), "=d" (edx));
    if (!(edx & CPUID_FXSR)) {
        PANIC("fpu_init: the CPU has no fxsave");
    }

    uint32_t cr0, cr4;
    __asm__ __volatile__ ("movl %%cr0, %0" : "=r" (cr0));
    cr0 = (cr0 & ~(CR0_EM | CR0_TS)) | CR0_MP | CR0_NE;
    __asm__ __volatile__ ("movl %0, %%cr0" : : "r" (cr0));
    __asm__ __volatile__ ("movl %%cr4, %0" : "=r" (cr4));
    cr4 |= CR4_OSFXSR | ((edx & CPUID_SSE) ? CR4_OSXMMEXCPT : 0);
    __asm__ __volatile__ ("movl %0, %%cr4" : : "r" (cr4));
    __asm__ __volatile__ ("fninit");
}

void arch_init(void) {
    gdt_init();
    idt_install();      // exceptions, the PIC's IRQs, int 0x80
    fpu_init();
}

void arch_init_devices(void) {
    pit_init();
    keyboard_init();            // console input from the keyboard (VGA window)
    uart8250_input_init();      // ... and from COM1 (`make run`'s terminal)
    ide_init(boot_info.disk_count);
}
