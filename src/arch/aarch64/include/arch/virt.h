#ifndef MAY_ARCH_VIRT_H
#define MAY_ARCH_VIRT_H

/* The board: QEMU's "virt" machine (hw/arm/virt.c), with GICv2. Physical
 * addresses of the devices' registers, and their interrupt IDs. */

#define VIRT_GICD_BASE      0x08000000UL    // GIC distributor
#define VIRT_GICC_BASE      0x08010000UL    // GIC CPU interface
#define VIRT_GIC_SIZE       0x20000UL

#define VIRT_UART_BASE      0x09000000UL    // PL011
#define VIRT_UART_SIZE      0x1000UL
#define VIRT_UART_IRQ       33              // SPI 1

#define VIRT_VIRTIO_BASE    0x0a000000UL    // 32 virtio-mmio transports
#define VIRT_VIRTIO_STRIDE  0x200UL
#define VIRT_VIRTIO_COUNT   32
#define VIRT_VIRTIO_IRQ     48              // SPI 16 + n for transport n

#define VIRT_TIMER_IRQ      27              // the EL1 virtual timer (PPI 11)
#define VIRT_TIMER_EL2_IRQ  26              // the EL2 physical timer (PPI 10)

#endif
