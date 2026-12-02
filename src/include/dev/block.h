#ifndef MAY_DEV_BLOCK_H
#define MAY_DEV_BLOCK_H

/* Disks (device/block.c). A driver fills in a struct block_device and
 * registers it; its MBR partitions are then on partition_list, where the
 * filesystem looks for the one to mount. */

#include <lib/list.h>
#include <kernel/bitmap.h>
#include <stdint.h>
#include <stdbool.h>
#include <fs/superblock.h>

#define SECTOR_SIZE             512
#define MAXIMUM_LOGIC_PARTS_NUM 8

struct block_device;

// partition structure
typedef struct _partition {
    uint32_t start_lba;          // Start Sector
    uint32_t sec_cnt;            // Sector Number
    struct block_device* my_disk;   // disk which contains this partition
    list_elem part_tag;          // tag of queue
    char name[ 8 ];              // partition name
    super_block* sb;             // partition's super_block
    bitmap block_bitmap;         // block_bitmap
    bitmap inode_bitmap;         // inode_bitmap
    list open_inodes;            // open_inodes of this partition
} partition, PARTITION, *PPARTITION;

struct block_device {
    char name[8];                // "sda", "vda", ...
    bool boot_disk;              // holds the kernel: no partitions to look at
    /* cnt sectors at lba; they block until done. */
    void (*read)(struct block_device* dev, uint32_t lba, void* buf, uint32_t cnt);
    void (*write)(struct block_device* dev, uint32_t lba, const void* buf, uint32_t cnt);

    partition prim_parts[4];                           // primary support up to 4 parts
    partition logic_parts[MAXIMUM_LOGIC_PARTS_NUM];    // logic support up to 8 parts
};

typedef struct block_device disk, DISK, *PDISK;

extern list partition_list;

void block_init(void);
void block_register(struct block_device* dev);

static inline void block_read(struct block_device* dev, uint32_t lba, void* buf, uint32_t cnt) {
    dev->read(dev, lba, buf, cnt);
}

static inline void block_write(struct block_device* dev, uint32_t lba, const void* buf, uint32_t cnt) {
    if (cnt > 0) {
        dev->write(dev, lba, buf, cnt);
    }
}

#endif
