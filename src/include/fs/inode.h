#ifndef MAY_FS_INODE_H
#define MAY_FS_INODE_H

#include <system.h>
#include <dev/block.h>
#include <kernel/memory.h>
#include <kernel/thread.h>
#include <lib/list.h>
#include <lib/sync.h>
#include <stdint.h>

/* i_sectors: 12 direct blocks, then a single-indirect block (128 more
 * block numbers), then a double-indirect one (128 single-indirect blocks):
 * 16524 blocks, about 8 MB. Directories don't use the double-indirect one.
 * 0 means no block. */
#define INODE_SECTORS   14
#define DIRECT_BLOCKS   12
#define INDIRECT_SLOT   12
#define DOUBLE_SLOT     13
#define PTRS_PER_BLOCK  (SECTOR_SIZE / 4)   // blocks are sectors
#define MAX_FILE_BLOCKS (DIRECT_BLOCKS + PTRS_PER_BLOCK + PTRS_PER_BLOCK * PTRS_PER_BLOCK)

/* An inode as stored in the inode table: a fixed 64-byte layout, the same on
 * every architecture, so 8 inodes fill a sector and none spans two. (Before
 * the double-indirect block, its slot was a reserved 0: old disks read the
 * same.) */
typedef struct _disk_inode {
    uint32_t i_number;
    uint32_t i_size;
    uint32_t i_sectors[INODE_SECTORS];
} __attribute__((packed)) disk_inode;

_Static_assert(sizeof(disk_inode) == 64, "the inode table layout is 64-byte inodes");

/* An open inode in memory, shared by all processes (part->open_inodes). */
typedef struct _inode {
    uint32_t i_number;          // inode number

    // if inode is file, i_size : file size
    // if inode is directory, i_size : sizeof all directory entries
    uint32_t i_size;

    uint32_t i_open_cnts;    // file opend count
    bool write_deny;         // a file is open for writing (one writer at a time)

    uint32_t i_sectors[INODE_SECTORS];     // as in disk_inode

    /* Held by file_read and file_write: processes sharing an open file
     * (fork, dup2) don't go through its blocks at the same time. */
    lock rw_lock;

    list_elem inode_tag;    // to support inode cache
} inode, INODE, *PINODE;

PINODE inode_open(PPARTITION part, uint32_t inode_no);
void inode_sync(PPARTITION part, PINODE inode, void* io_buf);
void inode_init(uint32_t inode_no, PINODE new_inode);
void inode_close(PINODE inode);
void inode_release(PPARTITION part, uint32_t inode_no);

#endif