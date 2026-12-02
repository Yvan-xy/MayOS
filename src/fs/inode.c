#include <fs/fs.h>
#include <fs/file.h>
#include <fs/inode.h>
#include <lib/debug.h>
#include <kernel/interrupt.h>

#define INODES_PER_SECTOR ( SECTOR_SIZE / sizeof( disk_inode ) )

// sector of the inode table holding inode_no, and its slot in that sector
static uint32_t inode_sector( PPARTITION part, uint32_t inode_no, uint32_t* slot ) {
    ASSERT( inode_no < MAX_FILES_PER_PART );
    *slot = inode_no % INODES_PER_SECTOR;
    return part->sb->inode_table_lba + inode_no / INODES_PER_SECTOR;
}

// write inode to partition
// io_buf is the buffer to ide write (one sector)
void inode_sync( PPARTITION part, PINODE inode, void* io_buf ) {
    uint32_t slot;
    uint32_t lba = inode_sector( part, inode->i_number, &slot );
    disk_inode* table = ( disk_inode* )io_buf;

    block_read( part->my_disk, lba, table, 1 );
    memset( &table[ slot ], 0, sizeof( disk_inode ) );
    table[ slot ].i_number = inode->i_number;
    table[ slot ].i_size = inode->i_size;
    memcpy( table[ slot ].i_sectors, inode->i_sectors, sizeof( inode->i_sectors ) );
    block_write( part->my_disk, lba, table, 1 );
}

// return the inode according to the inode number
PINODE inode_open( PPARTITION part, uint32_t inode_no ) {
    // firstly find inode in the open_inodes list
    // store in memory in order to increase speed
    list_elem* elem = part->open_inodes.head.next;
    PINODE inode_found;
    while ( elem != &part->open_inodes.tail ) {
        inode_found = elem2entry( INODE, inode_tag, elem );
        if ( inode_found->i_number == inode_no ) {
            inode_found->i_open_cnts++;
            return inode_found;
        }
        elem = elem->next;
    }

    // since cannot find inode in open_inodes list, we load it from disk and add to open_inodes list
    // in-memory inodes are shared by every process: kernel memory
    inode_found = ( PINODE )kmalloc( sizeof( INODE ) );
    disk_inode* table = ( disk_inode* )kmalloc( SECTOR_SIZE );
    if ( inode_found == NULL || table == NULL ) {
        PANIC( "inode_open: out of kernel memory" );
    }
    uint32_t slot;
    block_read( part->my_disk, inode_sector( part, inode_no, &slot ), table, 1 );

    memset( inode_found, 0, sizeof( INODE ) );
    inode_found->i_number = table[ slot ].i_number;
    inode_found->i_size = table[ slot ].i_size;
    memcpy( inode_found->i_sectors, table[ slot ].i_sectors, sizeof( inode_found->i_sectors ) );
    kfree( table );

    // according to the Locality_of_reference, we add this inode to the front of the open_cnts lists
    list_push( &part->open_inodes, &inode_found->inode_tag );
    inode_found->i_open_cnts = 1;
    return inode_found;
}

// close the inode or decrease the inode_open_cnts
void inode_close( PINODE inode ) {
    INTR_STATUS old_status = close_intr();
    if ( --inode->i_open_cnts == 0 ) {
        // if inode_open_cnts==0, i.e. no application use this inode, then remove this inode
        list_remove( &inode->inode_tag );
        kfree( inode );
    }
    set_intr_status( old_status );
}

// clear the inode of the partition
// TODO : only for debug
static void inode_delete( PPARTITION part, uint32_t inode_no, void* io_buf ) {
    uint32_t slot;
    uint32_t lba = inode_sector( part, inode_no, &slot );
    disk_inode* table = ( disk_inode* )io_buf;
    block_read( part->my_disk, lba, table, 1 );
    memset( &table[ slot ], 0, sizeof( disk_inode ) );
    block_write( part->my_disk, lba, table, 1 );
}

/* 回收inode的数据块和inode本身 */
void inode_release( PPARTITION part, uint32_t inode_no ) {
    PINODE inode_to_del = inode_open( part, inode_no );
    ASSERT( inode_to_del->i_number == inode_no );

    // release all blocks of inode
    uint8_t block_idx = 0, block_cnt = 12;
    uint32_t block_bitmap_idx;
    uint32_t all_blocks[ 140 ] = {0};  // 12 direct blocks + 128 indirect blocks

    // 1. store direct blocks to all_blocks
    while ( block_idx < 12 ) {
        all_blocks[ block_idx ] = inode_to_del->i_sectors[ block_idx ];
        block_idx++;
    }

    // 2. if indirect blocks table allocated, store 128 indirect blocks to all_blocks[12~] and release indirect blocks table
    if ( inode_to_del->i_sectors[ 12 ] != 0 ) {
        block_read( part->my_disk, inode_to_del->i_sectors[ 12 ], all_blocks + 12, 1 );
        block_cnt = 140;

        // release indirect blocks table
        block_bitmap_idx = inode_to_del->i_sectors[ 12 ] - part->sb->data_start_lba;
        ASSERT( block_bitmap_idx > 0 );
        bitmap_set( &part->block_bitmap, block_bitmap_idx, 0 );
        bitmap_sync( cur_part, block_bitmap_idx, BLOCK_BITMAP );
    }

    // 3. release blocks according to the all_blocks
    block_idx = 0;
    while ( block_idx < block_cnt ) {
        if ( all_blocks[ block_idx ] != 0 ) {
            block_bitmap_idx = 0;
            block_bitmap_idx = all_blocks[ block_idx ] - part->sb->data_start_lba;
            ASSERT( block_bitmap_idx > 0 );
            bitmap_set( &part->block_bitmap, block_bitmap_idx, 0 );
            bitmap_sync( cur_part, block_bitmap_idx, BLOCK_BITMAP );
        }
        block_idx++;
    }

    // release inode bitmap
    bitmap_set( &part->inode_bitmap, inode_no, 0 );
    bitmap_sync( cur_part, inode_no, INODE_BITMAP );

    /***********************************************/
    // TODO : debug
    // iode_delete is only for debug.
    // it's no need to clear inode in the disk.
    // The inode is allocated in bitmap, it can be replaced when it was realloced again.
    void* io_buf = kmalloc( SECTOR_SIZE );
    inode_delete( part, inode_no, io_buf );
    kfree( io_buf );
    /***********************************************/

    inode_close( inode_to_del );
}

// init inode
void inode_init( uint32_t inode_no, PINODE new_inode ) {
    new_inode->i_number = inode_no;
    new_inode->i_size = 0;
    new_inode->i_open_cnts = 0;
    new_inode->write_deny = false;

    // init i_sectors block tables
    uint8_t sec_idx = 0;
    while ( sec_idx < 13 ) {
        // i_sectors[12] is primary indirect block pointer
        new_inode->i_sectors[ sec_idx ] = 0;
        sec_idx++;
    }
}
