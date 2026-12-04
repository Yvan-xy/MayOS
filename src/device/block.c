/* Registered disks and their MBR partitions. */
#include <system.h>
#include <lib/debug.h>
#include <lib/printk.h>
#include <dev/block.h>
#include <kernel/memory.h>

list partition_list;

/* An MBR partition table entry (16 bytes). */
typedef struct _PARTITION_TABLE_ENREY {
    uint8_t bootable;       // bootable
    uint8_t start_head;     // start head index
    uint8_t start_sector;   // start sector index
    uint8_t start_cylinder; // start cylinder index
    uint8_t partition_type; // partition(fs) type
    uint8_t end_head;       // end head index
    uint8_t end_sector;     // end sector index
    uint8_t end_cylinder;   // end cylinder index

    uint32_t start_lba;  // started lba of this sector
    uint32_t sector_cnt; // sector number of this sector
} __attribute__((packed)) partition_table_entry, PARTITION_TABLE_ENREY,
*PPARTITION_TABLE_ENREY;

// MBR or EBR
typedef struct _BOOT_SECTOR {
    uint8_t other[446];                       // boot code
    partition_table_entry partition_table[4]; // 4 partition table entries
    uint16_t signature;                       // boot sector ends with 0x55,0xaa
} __attribute__((packed)) boot_sector, BOOT_SECTOR, *PBOOT_SECTOR;

struct scan_state {
    uint32_t ext_lba_base;  // the first extended partition's start
    uint8_t p_no, l_no;     // primary and logical partitions found
    uint8_t records;        // partition tables read so far
};

/* The MBR and one extended boot record per logical partition: a chain
 * longer than that (or one that loops) is cut short. */
#define MAX_RECORDS (1 + MAXIMUM_LOGIC_PARTS_NUM)

static void partition_add(struct block_device* hd, partition* part, uint32_t start,
                          uint32_t sectors, uint32_t number) {
    part->start_lba = start;
    part->sec_cnt = sectors;
    part->my_disk = hd;
    snprintf(part->name, sizeof(part->name), "%s%d", hd->name, number);
    list_append(&partition_list, &part->part_tag);
    printk("   %s start_lba:0x%x, sec_cnt:0x%x\n", part->name, start, sectors);
}

/* Read the partition table at ext_lba: the MBR (0) or an extended boot
 * record, whose entries are relative to the first extended partition. */
static void partition_scan(struct block_device* hd, uint32_t ext_lba, struct scan_state* st) {
    if (st->records >= MAX_RECORDS || st->l_no >= MAXIMUM_LOGIC_PARTS_NUM) {
        return;
    }
    st->records++;
    PBOOT_SECTOR bs = kmalloc(sizeof(BOOT_SECTOR));     // not on the small kernel stack
    if (bs == NULL) {
        PANIC("partition_scan: out of memory");
    }
    block_read(hd, ext_lba, bs, 1);
    uint8_t part_idx;
    for (part_idx = 0; part_idx < 4; part_idx++) {
        PPARTITION_TABLE_ENREY p = &bs->partition_table[part_idx];
        if (p->partition_type == 0x5) {     // extended partition
            if (p->start_lba == 0) {
                continue;   // would point back at the MBR or the first EBR
            }
            if (st->ext_lba_base == 0) {
                st->ext_lba_base = p->start_lba;
                partition_scan(hd, p->start_lba, st);
            } else {
                partition_scan(hd, p->start_lba + st->ext_lba_base, st);
            }
        } else if (p->partition_type != 0) {
            if (ext_lba == 0) {
                if (st->p_no >= 4) {
                    continue;   // the MBR again, through a broken chain
                }
                partition_add(hd, &hd->prim_parts[st->p_no], p->start_lba, p->sector_cnt,
                              st->p_no + 1);
                st->p_no++;
            } else if (st->l_no < MAXIMUM_LOGIC_PARTS_NUM) {    // ignore the rest
                partition_add(hd, &hd->logic_parts[st->l_no], ext_lba + p->start_lba,
                              p->sector_cnt, st->l_no + 5);  // logical ones start at 5
                st->l_no++;
            }
        }
    }
    kfree(bs);
}

void block_init(void) {
    list_init(&partition_list);
}

void block_register(struct block_device* dev) {
    if (dev->boot_disk) {
        return;
    }
    struct scan_state st = {0, 0, 0, 0};
    partition_scan(dev, 0, &st);
}
