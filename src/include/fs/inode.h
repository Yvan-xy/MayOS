#ifndef MAY_FS_INODE_H
#define MAY_FS_INODE_H

#include <system.h>
#include <dev/block.h>
#include <kernel/memory.h>
#include <kernel/thread.h>
#include <lib/list.h>
#include <stdint.h>

#define INODE_SECTORS 13     // 12 direct blocks, then the single indirect block

/* An inode as stored in the inode table: a fixed 64-byte layout, the same on
 * every architecture, so 8 inodes fill a sector and none spans two. */
typedef struct _disk_inode {
    uint32_t i_number;
    uint32_t i_size;
    uint32_t i_sectors[INODE_SECTORS];
    uint32_t reserved;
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

    // i_sectors[0-11]: direct block;
    // i_sectors[12]: indirect block;
    uint32_t i_sectors[INODE_SECTORS];

    list_elem inode_tag;    // to support inode cache
} inode, INODE, *PINODE;

PINODE inode_open(PPARTITION part, uint32_t inode_no);
void inode_sync(PPARTITION part, PINODE inode, void* io_buf);
void inode_init(uint32_t inode_no, PINODE new_inode);
void inode_close(PINODE inode);
void inode_release(PPARTITION part, uint32_t inode_no);

#endif