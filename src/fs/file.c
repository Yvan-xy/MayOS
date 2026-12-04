#include <fs/fs.h>
#include <fs/file.h>
#include <fs/pipe.h>
#include <lib/debug.h>
#include <lib/printk.h>
#include <kernel/thread.h>
#include <kernel/interrupt.h>


// file_table
FILE file_table[ MAX_FILE_OPEN ];

// take a free slot in the global file_table (FILE_RESERVED until the
// caller fills it in or frees it): an open may wait for the disk before it
// does, and nobody else may take the slot meanwhile.
// return -1 if fail
int32_t get_free_slot_in_global( void ) {
    uint32_t fd_idx = CONSOLE_FILE + 1;
    INTR_STATUS old_status = close_intr();
    while ( fd_idx < MAX_FILE_OPEN ) {
        if ( file_table[ fd_idx ].fd_kind == FILE_FREE ) {
            file_table[ fd_idx ].fd_kind = FILE_RESERVED;
            break;
        }
        fd_idx++;
    }
    set_intr_status( old_status );
    if ( fd_idx == MAX_FILE_OPEN ) {
        printk( "exceed max open files\n" );
        return -1;
    }
    return fd_idx;
}

// install global_fd_idx in the lowest free fd of the process
// return index if success
// return -1 if fail
int32_t pcb_fd_install( int32_t global_fd_idx ) {
    struct task_struct* cur = running_thread();
    uint8_t local_fd_idx = 0;
    while ( local_fd_idx < MAX_FILES_OPEN_PER_PROC ) {
        if ( cur->fd_table[ local_fd_idx ] == -1 ) {  // free_slot
            cur->fd_table[ local_fd_idx ] = global_fd_idx;
            break;
        }
        local_fd_idx++;
    }
    if ( local_fd_idx == MAX_FILES_OPEN_PER_PROC ) {
        printk( "exceed max open files_per_proc\n" );
        return -1;
    }
    return local_fd_idx;
}

// alloc an inode and return inode index
int32_t inode_bitmap_alloc( PPARTITION part ) {
    int32_t bit_idx = bitmap_scan( &part->inode_bitmap, 1, SKIP_ZERO );
    if ( bit_idx == -1 ) {
        return -1;
    }
    bitmap_set( &part->inode_bitmap, bit_idx, 1 );
    return bit_idx;
}

// alloc a block and return sector(block) addr
int32_t block_bitmap_alloc( PPARTITION part ) {
    int32_t bit_idx = bitmap_scan( &part->block_bitmap, 1, SKIP_ZERO );
    if ( bit_idx == -1 ) {
        return -1;
    }
    bitmap_set( &part->block_bitmap, bit_idx, 1 );
    return ( part->sb->data_start_lba + bit_idx );  // address
}

// sync bitmap (contains bit_idx) from memory to disk
void bitmap_sync( PPARTITION part, uint32_t bit_idx, uint8_t btmp_type ) {
    uint32_t offset_sector = bit_idx / 4096;
    uint32_t offset_size = offset_sector * BLOCK_SIZE;
    uint32_t sec_lba;
    uint8_t* bitmap_off;

    // cope with INODE_BITMAP or BLOCK_BITMAP
    if ( btmp_type == INODE_BITMAP ) {
        sec_lba = part->sb->inode_bitmap_lba + offset_sector;
        bitmap_off = part->inode_bitmap.bits + offset_size;
    } else {
        ASSERT( btmp_type == BLOCK_BITMAP );
        sec_lba = part->sb->block_bitmap_lba + offset_sector;
        bitmap_off = part->block_bitmap.bits + offset_size;
    }
    // sync a sector
    block_write( part->my_disk, sec_lba, bitmap_off, 1 );
}

// create file and return its fd
// return -1 if fail
int32_t file_create( PDIR parent_dir, char* filename, uint8_t flag ) {
    void* io_buf = kmalloc( 1024 );  // buffer
    if ( io_buf == NULL ) {
        printk( "in file_creat: kmalloc for io_buf failed\n" );
        return -1;
    }

    uint8_t rollback_step = 0;  // rollback step

    /* alloc inode */
    int32_t inode_no = inode_bitmap_alloc( cur_part );
    if ( inode_no == -1 ) {
        printk( "in file_creat: allocate inode failed\n" );
        kfree( io_buf );
        return -1;
    }

    // in-memory inodes are shared by every process (open_inodes): kernel memory
    PINODE new_file_inode = ( PINODE )kmalloc( sizeof( INODE ) );
    if ( new_file_inode == NULL ) {
        printk( "file_create: kmalloc for inode failded\n" );
        rollback_step = 1;
        goto rollback;
    }
    inode_init( inode_no, new_file_inode );  // init inode

    /* return file_table index */
    int fd_idx = get_free_slot_in_global();
    if ( fd_idx == -1 ) {
        printk( "exceed max open files\n" );
        rollback_step = 2;
        goto rollback;
    }

    file_table[ fd_idx ].fd_kind = FILE_INODE;
    file_table[ fd_idx ].fd_inode = new_file_inode;
    file_table[ fd_idx ].fd_pos = 0;
    file_table[ fd_idx ].fd_flag = flag;
    file_table[ fd_idx ].fd_refs = 1;
    // like file_open: a writer holds write_deny, which file_close releases
    file_table[ fd_idx ].fd_inode->write_deny = ( flag & ( O_WRONLY | O_RDWR ) ) != 0;

    DIR_ENTRY new_dir_entry;
    memset( &new_dir_entry, 0, sizeof( DIR_ENTRY ) );

    create_dir_entry( filename, inode_no, FT_REGULAR, &new_dir_entry );  // create_dir_entry can't cause error

    /* sync data to disk */
    /* 1. new_dir_entry is installed in parent_dir, sync parent_dir to disk*/
    if ( !sync_dir_entry( parent_dir, &new_dir_entry, io_buf ) ) {
        printk( "sync dir_entry to disk failed\n" );
        rollback_step = 3;
        goto rollback;
    }

    memset( io_buf, 0, 1024 );
    /* 2. sync parent dir inode to disk */
    inode_sync( cur_part, parent_dir->inode, io_buf );

    memset( io_buf, 0, 1024 );
    /* 3. sync file inode to disk */
    inode_sync( cur_part, new_file_inode, io_buf );

    /* 4. sync inode_bitmap */
    bitmap_sync( cur_part, inode_no, INODE_BITMAP );

    /* 5. append new file inode to open_inodes list */
    list_push( &cur_part->open_inodes, &new_file_inode->inode_tag );
    new_file_inode->i_open_cnts = 1;

    kfree( io_buf );
    int32_t local_fd = pcb_fd_install( fd_idx );
    if ( local_fd == -1 ) {
        file_close( &file_table[ fd_idx ] );     // the file exists, but there's no fd for it
    }
    return local_fd;

    /* error handler: rollback to recover resources */
rollback:
    switch ( rollback_step ) {
    case 3:
        /* reset file_table */
        memset( &file_table[ fd_idx ], 0, sizeof( FILE ) );
    case 2:
        kfree( new_file_inode );
    case 1:
        /* reset inode_no in inode bitmap */
        bitmap_set( &cur_part->inode_bitmap, inode_no, 0 );
        break;
    }
    kfree( io_buf );
    return -1;
}

// open inode file and return fd in pcb
int32_t file_open( uint32_t inode_no, uint8_t flag ) {
    int fd_idx = get_free_slot_in_global();
    if ( fd_idx == -1 ) {
        printk( "Exceed max open files\n" );
        return -1;
    }
    PINODE inode = inode_open( cur_part, inode_no );

    if ( flag & O_WRONLY || flag & O_RDWR ) {  // only one writer at a time
        INTR_STATUS old_status = close_intr();
        bool busy = inode->write_deny;
        inode->write_deny = true;
        set_intr_status( old_status );
        if ( busy ) {
            inode_close( inode );
            file_table[ fd_idx ].fd_kind = FILE_FREE;
            printk( "File cannot be write now, try again later\n" );
            return -1;
        }
    }

    file_table[ fd_idx ].fd_kind = FILE_INODE;
    file_table[ fd_idx ].fd_inode = inode;
    file_table[ fd_idx ].fd_pos = 0;  // reset fd_pos to 0, i.e. point to file head when initially open file
    file_table[ fd_idx ].fd_flag = flag;
    file_table[ fd_idx ].fd_refs = 1;

    int32_t local_fd = pcb_fd_install( fd_idx );
    if ( local_fd == -1 ) {
        file_close( &file_table[ fd_idx ] );
    }
    return local_fd;
}

// close file: drop one reference (fork shares open files), release the
// inode with the last one
int32_t file_close( PFILE file ) {
    if ( file == NULL || file->fd_kind == FILE_FREE ) {
        return -1;
    }
    if ( file->fd_kind == FILE_CONSOLE ) {     // there for good
        return 0;
    }
    ASSERT( file->fd_refs > 0 );
    if ( --file->fd_refs > 0 ) {
        return 0;
    }
    if ( file->fd_kind == FILE_PIPE ) {
        pipe_close( file->fd_pipe, ( file->fd_flag & O_WRONLY ) != 0 );
        file->fd_pipe = NULL;
    } else {
        if ( file->fd_flag & ( O_WRONLY | O_RDWR ) ) {     // this file held write_deny
            file->fd_inode->write_deny = false;
        }
        inode_close( file->fd_inode );
        file->fd_inode = NULL;
    }
    file->fd_kind = FILE_FREE;
    return 0;
}

void file_dup( int32_t global_fd ) {
    if ( file_table[ global_fd ].fd_kind != FILE_CONSOLE ) {
        file_table[ global_fd ].fd_refs++;
    }
}

int32_t file_put( int32_t global_fd ) {
    return file_close( &file_table[ global_fd ] );
}

static int32_t alloc_synced_block( void ) {
    int32_t lba = block_bitmap_alloc( cur_part );
    if ( lba != -1 ) {
        bitmap_sync( cur_part, lba - cur_part->sb->data_start_lba, BLOCK_BITMAP );
    }
    return lba;
}

/* An index block (a block of block numbers) kept in memory while a read or
 * write goes through a file; written back when it changed. */
struct index_cache {
    uint32_t lba;               // the block in entries, 0 if none
    bool dirty;
    uint32_t entries[ PTRS_PER_BLOCK ];
};

/* The two index blocks a block number may go through: the double-indirect
 * block, and the single-indirect block below it (or the inode's own). */
struct bmap_state {
    struct index_cache top, leaf;
};

static void cache_flush( struct index_cache* c ) {
    if ( c->lba != 0 && c->dirty ) {
        block_write( cur_part->my_disk, c->lba, c->entries, 1 );
        c->dirty = false;
    }
}

/* Load the index block whose number is in *where into c, first making a
 * new (empty) one if there is none and create is set. owner is the cache
 * *where is in, NULL for the inode (synced by the caller). False if there
 * is none, or the disk is full. */
static bool index_load( uint32_t* where, struct index_cache* owner, bool create,
                        struct index_cache* c ) {
    if ( *where == 0 ) {
        if ( !create ) {
            return false;
        }
        int32_t lba = alloc_synced_block();
        if ( lba == -1 ) {
            return false;
        }
        cache_flush( c );
        memset( c->entries, 0, sizeof( c->entries ) );
        // on disk too, before anything points at it
        block_write( cur_part->my_disk, lba, c->entries, 1 );
        c->lba = lba;
        c->dirty = false;
        *where = lba;
        if ( owner != NULL ) {
            owner->dirty = true;
        }
        return true;
    }
    if ( c->lba != *where ) {
        cache_flush( c );
        block_read( cur_part->my_disk, *where, c->entries, 1 );
        c->lba = *where;
    }
    return true;
}

/* The data block whose number is in *where, allocated if there is none and
 * create is set (*fresh then tells). 0: a hole; -1: the disk is full. */
static int32_t data_block( uint32_t* where, struct index_cache* owner, bool create, bool* fresh ) {
    if ( *where == 0 && create ) {
        int32_t lba = alloc_synced_block();
        if ( lba == -1 ) {
            return -1;
        }
        *where = lba;
        *fresh = true;
        if ( owner != NULL ) {
            owner->dirty = true;
        }
    }
    return *where;
}

/* The LBA of block idx of inode: 12 direct blocks, then 128 through the
 * single-indirect block, then 128 * 128 through the double-indirect one.
 * With create, missing blocks (data and index) are allocated. Returns 0
 * for a hole, -1 if the disk is full; *fresh says the block is new. */
static int32_t bmap( PINODE inode, uint32_t idx, bool create, struct bmap_state* st, bool* fresh ) {
    *fresh = false;
    ASSERT( idx < MAX_FILE_BLOCKS );
    if ( idx < DIRECT_BLOCKS ) {
        return data_block( &inode->i_sectors[ idx ], NULL, create, fresh );
    }
    idx -= DIRECT_BLOCKS;
    uint32_t* table = &inode->i_sectors[ INDIRECT_SLOT ];
    struct index_cache* owner = NULL;
    if ( idx >= PTRS_PER_BLOCK ) {
        idx -= PTRS_PER_BLOCK;
        if ( !index_load( &inode->i_sectors[ DOUBLE_SLOT ], NULL, create, &st->top ) ) {
            return create ? -1 : 0;
        }
        table = &st->top.entries[ idx / PTRS_PER_BLOCK ];
        owner = &st->top;
        idx %= PTRS_PER_BLOCK;
    }
    if ( !index_load( table, owner, create, &st->leaf ) ) {
        return create ? -1 : 0;
    }
    return data_block( &st->leaf.entries[ idx ], &st->leaf, create, fresh );
}

static void bmap_done( struct bmap_state* st ) {
    cache_flush( &st->leaf );
    cache_flush( &st->top );
}

/*  write count bytes from buf to file at its current position, growing the
    file as needed
    return written bytes number if success
    return -1 if fail
 */
int32_t file_write( PFILE file, const void* buf, uint32_t count ) {
    PINODE inode = file->fd_inode;
    uint32_t pos = file->fd_pos;
    if ( count == 0 ) {
        return 0;
    }
    if ( pos + count < pos || pos + count > BLOCK_SIZE * MAX_FILE_BLOCKS ) {
        printk( "Exceed max file_size %d bytes, write file failed\n", BLOCK_SIZE * MAX_FILE_BLOCKS );
        return -1;
    }

    // 2 sectors: inode_sync may read an inode spanning two sectors into it
    uint8_t* io_buf = kmalloc( 2 * BLOCK_SIZE );
    struct bmap_state* st = kmalloc( sizeof( *st ) );     // zeroed: no index block loaded
    if ( io_buf == NULL || st == NULL ) {
        printk( "file_write: kmalloc failed\n" );
        kfree( io_buf );
        kfree( st );
        return -1;
    }
    lock_acquire( &inode->rw_lock );

    const uint8_t* src = buf;
    uint32_t written = 0;
    while ( written < count ) {
        uint32_t idx = pos / BLOCK_SIZE;
        uint32_t off = pos % BLOCK_SIZE;
        uint32_t chunk = BLOCK_SIZE - off;
        if ( chunk > count - written ) {
            chunk = count - written;
        }

        bool fresh;
        int32_t lba = bmap( inode, idx, true, st, &fresh );
        if ( lba == -1 ) {
            printk( "file_write: disk full\n" );
            break;
        }
        if ( chunk < BLOCK_SIZE ) {     // keep the rest of the block
            if ( fresh ) {
                memset( io_buf, 0, BLOCK_SIZE );
            } else {
                block_read( cur_part->my_disk, lba, io_buf, 1 );
            }
        }
        memcpy( io_buf + off, src + written, chunk );
        block_write( cur_part->my_disk, lba, io_buf, 1 );

        pos += chunk;
        written += chunk;
    }

    bmap_done( st );
    if ( pos > inode->i_size ) {
        inode->i_size = pos;
    }
    file->fd_pos = pos;
    inode_sync( cur_part, inode, io_buf );
    lock_release( &inode->rw_lock );

    kfree( st );
    kfree( io_buf );
    return written > 0 ? ( int32_t )written : -1;
}

/*  read count bytes from file to buf
    return read bytes number, 0 at the end of the file, -1 on failure
    */
int32_t file_read( PFILE file, void* buf, uint32_t count ) {
    PINODE inode = file->fd_inode;
    if ( count == 0 ) {
        return 0;
    }
    uint8_t* io_buf = kmalloc( BLOCK_SIZE );
    struct bmap_state* st = kmalloc( sizeof( *st ) );
    if ( io_buf == NULL || st == NULL ) {
        printk( "file_read: kmalloc failed\n" );
        kfree( io_buf );
        kfree( st );
        return -1;
    }
    lock_acquire( &inode->rw_lock );
    uint32_t size = file->fd_pos < inode->i_size ? inode->i_size - file->fd_pos : 0;
    if ( size > count ) {
        size = count;
    }

    uint8_t* dst = buf;
    uint32_t done = 0;
    while ( done < size ) {
        uint32_t idx = file->fd_pos / BLOCK_SIZE;
        uint32_t off = file->fd_pos % BLOCK_SIZE;
        uint32_t chunk = BLOCK_SIZE - off;
        if ( chunk > size - done ) {
            chunk = size - done;
        }

        bool fresh;
        int32_t lba = bmap( inode, idx, false, st, &fresh );
        if ( lba == 0 ) {     // hole: reads as zeros
            memset( io_buf, 0, BLOCK_SIZE );
        } else {
            block_read( cur_part->my_disk, lba, io_buf, 1 );
        }
        memcpy( dst + done, io_buf + off, chunk );

        file->fd_pos += chunk;
        done += chunk;
    }

    lock_release( &inode->rw_lock );
    kfree( st );
    kfree( io_buf );
    return done;
}
