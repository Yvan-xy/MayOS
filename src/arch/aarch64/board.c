/* Which devices this aarch64 machine has, from its device tree. */
#include <system.h>
#include <lib/fdt.h>
#include <arch/board.h>
#include <arch/virt.h>

#define GIC_SPI         0       // an interrupt specifier's first cell
#define GIC_PPI         1
#define GIC_IRQ_CELLS   3       // the GIC's #interrupt-cells

/* "arm,armv8-timer" interrupts, in order */
#define TIMER_EL1_VIRT  2
#define TIMER_EL2_PHYS  3

struct board board;

/* A GIC interrupt specifier <type number flags> as an interrupt ID. */
static bool gic_irq(const struct fdt_node* node, uint32_t index, uint32_t* irq) {
    uint32_t spec[GIC_IRQ_CELLS];
    if (!fdt_interrupt(node, index, GIC_IRQ_CELLS, spec)) {
        return false;
    }
    if (spec[0] == GIC_SPI) {
        *irq = 32 + spec[1];
    } else if (spec[0] == GIC_PPI) {
        *irq = 16 + spec[1];
    } else {
        return false;
    }
    return true;
}

static bool device(const struct fdt_node* node, uint32_t reg, struct board_device* d) {
    uint64_t base, size;
    if (!fdt_reg(node, reg, &base, &size)) {
        return false;
    }
    d->base = base;
    d->size = size;
    return true;
}

static bool is_gicv2(const struct fdt_node* node) {
    return fdt_compatible(node, "arm,cortex-a15-gic") || fdt_compatible(node, "arm,gic-400")
           || fdt_compatible(node, "arm,cortex-a7-gic") || fdt_compatible(node, "arm,cortex-a9-gic");
}

struct found {
    bool uart, gic, timer;
    bool gicv3;
};

static bool visit(const struct fdt_node* node, void* arg) {
    struct found* f = arg;
    if (!fdt_enabled(node)) {
        return true;
    }
    if (!f->uart && fdt_compatible(node, "arm,pl011")) {
        f->uart = device(node, 0, &board.uart) && gic_irq(node, 0, &board.uart.irq);
    } else if (!f->gic && is_gicv2(node)) {
        f->gic = device(node, 0, &board.gicd) && device(node, 1, &board.gicc);
    } else if (fdt_compatible(node, "arm,gic-v3")) {
        f->gicv3 = true;
    } else if (!f->timer && fdt_compatible(node, "arm,armv8-timer")) {
        f->timer = gic_irq(node, TIMER_EL1_VIRT, &board.timer_irq)
                   && gic_irq(node, TIMER_EL2_PHYS, &board.timer_el2_irq);
    } else if (fdt_compatible(node, "virtio,mmio") && board.virtio_count < BOARD_MAX_VIRTIO) {
        struct board_device* d = &board.virtio[board.virtio_count];
        if (device(node, 0, d) && gic_irq(node, 0, &d->irq)) {
            board.virtio_count++;
        }
    }
    return true;
}

static void qemu_virt(void) {
    board.uart = (struct board_device){VIRT_UART_BASE, VIRT_UART_SIZE, VIRT_UART_IRQ};
    board.gicd = (struct board_device){VIRT_GICD_BASE, VIRT_GICD_SIZE, 0};
    board.gicc = (struct board_device){VIRT_GICC_BASE, VIRT_GICC_SIZE, 0};
    board.timer_irq = VIRT_TIMER_IRQ;
    board.timer_el2_irq = VIRT_TIMER_EL2_IRQ;
    board.virtio_count = VIRT_VIRTIO_COUNT;
    uint32_t i;
    for (i = 0; i < VIRT_VIRTIO_COUNT; i++) {
        board.virtio[i] = (struct board_device){
            VIRT_VIRTIO_BASE + i * VIRT_VIRTIO_STRIDE, VIRT_VIRTIO_STRIDE, VIRT_VIRTIO_IRQ + i};
    }
}

void board_init(const void* dtb) {
    memset(&board, 0, sizeof(board));
    if (!fdt_valid(dtb)) {
        qemu_virt();
        board.missing = "no device tree from the firmware: assuming QEMU virt";
        return;
    }
    board.from_dtb = true;
    struct found f = {false, false, false, false};
    fdt_walk(dtb, visit, &f);
    if (!f.uart) {
        // no console to complain on otherwise
        board.uart = (struct board_device){VIRT_UART_BASE, VIRT_UART_SIZE, VIRT_UART_IRQ};
        board.missing = "no PL011 in the device tree: assuming QEMU virt's";
    } else if (!f.gic) {
        board.missing = f.gicv3 ? "the interrupt controller is a GICv3; only GICv2 is supported"
                                : "no GICv2 in the device tree";
    } else if (!f.timer) {
        board.missing = "no arm,armv8-timer in the device tree";
    }
}
