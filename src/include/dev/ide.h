#ifndef MAY_IDE_H
#define MAY_IDE_H

/* The PC's two ATA (IDE) channels, PIO mode (device/ide.c). */

#include <lib/sync.h>
#include <stdint.h>
#include <dev/block.h>

struct _ide_channel;

typedef struct _ide_disk {
    struct block_device blk;            // first: ide.c casts between the two
    struct _ide_channel* my_channel;    // ide channel of this disk
    uint8_t dev_no;                     // master:0 ; slave:1
} ide_disk, *PIDE_DISK;

// ata channel's structure
typedef struct _ide_channel {
    char name[8];         // ata channel's name
    uint16_t port_base;   // base port of this channel
    uint8_t irq_no;       // the PIC's IRQ line
    lock lock;            // channel lock
    int expecting_intr;  // interrupt of waiting
    semaphore disk_done;  // semaphore to sleep/wake driver
    ide_disk devices[2];  // master&slave disk
} ide_channel, IDE_CHANNEL, *PIDE_CHANNEL;

/* Probe the first disk_count disks (as the BIOS counted them) and register
 * them. The first one, sda, is the boot disk. */
void ide_init(uint32_t disk_count);

#endif
