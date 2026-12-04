/* aarch64 entry from Limine (entry.S _start): take what the boot loader
 * found, set up our page tables and the console, fill in boot_info and
 * start the kernel. Also the arch's start-up hooks (kernel/arch.h). */
#include <system.h>
#include <limine.h>
#include <lib/debug.h>
#include <lib/printk.h>
#include <arch/cpu.h>
#include <arch/mmu.h>
#include <arch/board.h>
#include <dev/pl011.h>
#include <dev/virtio.h>
#include <kernel/arch.h>
#include <kernel/boot_info.h>

void gic_init(void);
void arm_timer_init(void);
extern char vectors[];

/* Requests to Limine (PROTOCOL.md), found between the two markers. */
__attribute__((used, section(".limine_requests_start")))
static volatile uint64_t requests_start[] = LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests")))
static volatile uint64_t base_revision[] = LIMINE_BASE_REVISION(6);

__attribute__((used, section(".limine_requests")))
static volatile struct limine_hhdm_request hhdm_request = {
    .id = LIMINE_HHDM_REQUEST_ID, .revision = 0,
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_memmap_request memmap_request = {
    .id = LIMINE_MEMMAP_REQUEST_ID, .revision = 0,
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_executable_address_request executable_request = {
    .id = LIMINE_EXECUTABLE_ADDRESS_REQUEST_ID, .revision = 0,
};

__attribute__((used, section(".limine_requests")))
static volatile struct limine_dtb_request dtb_request = {
    .id = LIMINE_DTB_REQUEST_ID, .revision = 0,
};

__attribute__((used, section(".limine_requests_end")))
static volatile uint64_t requests_end[] = LIMINE_REQUESTS_END_MARKER;

struct boot_info boot_info;

#define CPACR_FPEN_NONE (3UL << 20)     // FP/SIMD trap at neither EL0 nor EL1

void aarch64_main(void) {
    write_sysreg(vectors, vbar_el1);
    /* User programs may use FP/SIMD (switch_to saves it); the kernel
     * itself is built not to. */
    write_sysreg(CPACR_FPEN_NONE, cpacr_el1);
    __asm__ __volatile__ ("isb");

    /* Nothing can be printed before our page tables map the UART. */
    if (!LIMINE_BASE_REVISION_SUPPORTED(base_revision) || hhdm_request.response == NULL
            || memmap_request.response == NULL || executable_request.response == NULL
            || executable_request.response->virtual_base != KERNEL_VIRT_BASE) {
        arch_halt();
    }
    phys_map_base = hhdm_request.response->offset;
    kernel_phys_base = executable_request.response->physical_base;

    /* The device tree is in firmware memory, mapped by Limine's tables but
     * not by ours: read it first. */
    board_init(dtb_request.response ? (void*)dtb_request.response->dtb_ptr : NULL);
    mmu_init(memmap_request.response);
    pl011_init(phys_to_virt(board.uart.base));
    boot_info.disk_count = 0;

    char buf[128];
    snprintf(buf, sizeof(buf), "aarch64: EL%d, direct map at %p, kernel loaded at %p\n",
            (int)((read_sysreg(CurrentEL) >> 2) & 3), (void*)phys_map_base,
            (void*)kernel_phys_base);
    puts(buf);
    snprintf(buf, sizeof(buf), "aarch64: devices from %s: PL011 at %p, GIC at %p, %d virtio-mmio slots\n",
            board.from_dtb ? "the device tree" : "QEMU virt's map", (void*)board.uart.base,
            (void*)board.gicd.base, (int)board.virtio_count);
    puts(buf);
    if (board.missing != NULL) {
        puts("aarch64: ");
        puts(board.missing);
        puts("\n");
        if (board.from_dtb && (board.gicd.base == 0 || board.timer_irq == 0)) {
            PANIC("aarch64: the device tree lacks a device the kernel needs");
        }
    }

    kernel_main();
}

void arch_init(void) {
    gic_init();
}

void arch_init_devices(void) {
    arm_timer_init();
    pl011_input_init(board.uart.irq);
    uint32_t i;
    for (i = 0; i < board.virtio_count; i++) {
        virtio_mmio_probe(phys_to_virt(board.virtio[i].base), board.virtio[i].irq);
    }
}
