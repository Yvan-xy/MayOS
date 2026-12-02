#ifndef MAY_DEV_VIRTIO_H
#define MAY_DEV_VIRTIO_H

/* virtio devices on the MMIO transport (device/virtio_blk.c). */

#include <stdint.h>

/* Look at the transport whose registers are at regs (virtual address),
 * interrupting on irq; a block device there is registered as a disk
 * (vda, vdb, ...). Needs interrupts on. */
void virtio_mmio_probe(volatile void* regs, uint32_t irq);

#endif
