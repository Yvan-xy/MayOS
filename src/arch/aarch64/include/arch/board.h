#ifndef MAY_ARCH_BOARD_H
#define MAY_ARCH_BOARD_H

/* The devices the aarch64 kernel drives and where they are (board.c):
 * read from the device tree Limine passes, or QEMU virt's (arch/virt.h)
 * when the firmware gives none. Physical addresses, GIC interrupt IDs. */

#include <stdint.h>
#include <stdbool.h>
#include <kernel/mmu.h>

#define BOARD_MAX_VIRTIO 32

struct board_device {
    paddr_t base;
    uint64_t size;
    uint32_t irq;
};

struct board {
    bool from_dtb;
    struct board_device uart;           // a PL011
    struct board_device gicd, gicc;     // GICv2 distributor and CPU interface
    uint32_t timer_irq;                 // the EL1 virtual timer
    uint32_t timer_el2_irq;             // the EL2 physical timer
    uint32_t virtio_count;
    struct board_device virtio[BOARD_MAX_VIRTIO];   // virtio-mmio transports
    const char* missing;                // what the device tree lacked, if anything
};

extern struct board board;

/* Fill in board from the flattened device tree at dtb (a kernel address),
 * or with QEMU virt's devices if dtb is NULL. Runs before the console
 * exists: what's wrong is left in board.missing. */
void board_init(const void* dtb);

#endif
