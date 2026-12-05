#include <fs/fs.h>
#include <fs/dir.h>
#include <fs/file.h>
#include <fs/pipe.h>
#include <lib/debug.h>
#include <lib/printk.h>
#include <dev/console.h>
#include <dev/tty.h>
#include <fs/superblock.h>

PPARTITION cur_part;  // current partition cursor

// find the part_name partition and assign the cur to cur_part
static bool mount_partition(list_elem* pelem, intptr_t arg ) {
    char* part_name = ( char* )arg;
    PPARTITION part = elem2entry( PARTITION, part_tag, pelem );
    if ( !strcmp( part->name, part_name ) ) {
        cur_part = part;
        PDISK hd = cur_part->my_disk;

        // malloc sb_buf to store super block from disk
        PSUPER_BLOCK sb_buf = ( PSUPER_BLOCK )kmalloc( SECTOR_SIZE );

        // create super block of cur_part in memory
        cur_part->sb = ( PSUPER_BLOCK )kmalloc( sizeof( SUPER_BLOCK ) );
        if ( cur_part->sb == NULL ) {
            PANIC( "alloc memory failed!" );
        }

        // read super block
        memset( sb_buf, 0, SECTOR_SIZE );
        block_read( hd, cur_part->start_lba + 1, sb_buf, 1 );

        // copy sb_buf super block to partition's super block
        memcpy( cur_part->sb, sb_buf, sizeof( SUPER_BLOCK ) );

        // read disk's bitmap to memory
        cur_part->block_bitmap.bits = ( uint8_t* )kmalloc( sb_buf->block_bitmap_sectors * SECTOR_SIZE );
        if ( cur_part->block_bitmap.bits == NULL ) {
            PANIC( "alloc memory failed!" );
        }
        cur_part->block_bitmap.bitmap_bytes_len = sb_buf->block_bitmap_sectors * SECTOR_SIZE;
        // read bitmap from disk to block_bitmap.bits
        block_read( hd, sb_buf->block_bitmap_lba, cur_part->block_bitmap.bits, sb_buf->block_bitmap_sectors );
        /********************************************************************/

        /**********     read inode bitmap from disk to memory    ************/
        // printk( "Going to malloc %d  %d\n", sb_buf->inode_bitmap_sectors, sb_buf->inode_bitmap_sectors * SECTOR_SIZE );
        cur_part->inode_bitmap.bits = ( uint8_t* )kmalloc( sb_buf->inode_bitmap_sectors * SECTOR_SIZE );
        if ( cur_part->inode_bitmap.bits == NULL ) {
            PANIC( "alloc memory failed!" );
        }
        cur_part->inode_bitmap.bitmap_bytes_len = sb_buf->inode_bitmap_sectors * SECTOR_SIZE;
        // read inode bitmap from disk to inode_bitmap.bits
        block_read( hd, sb_buf->inode_bitmap_lba, cur_part->inode_bitmap.bits, sb_buf->inode_bitmap_sectors );
        /********************************************************************/

        list_init( &cur_part->open_inodes );
        kfree( sb_buf );
        printk( "mount %s done!\n", part->name );
        // return true to stop list_traversal because we have coped with the
        // cur_part
        return true;
    }
    return false;  // return false to continue list_traversal
}


// format partition, create file system; false if it is too small for one
static bool partition_format( PPARTITION part ) {
    uint32_t boot_sector_sects = 1;
    uint32_t super_block_sects = 1;
    // bitmap support maximum 4096 files
    uint32_t inode_bitmap_sects = DIV_ROUND_UP( MAX_FILES_PER_PART, BITS_PER_SECTOR );
    uint32_t inode_table_sects = DIV_ROUND_UP( ( ( sizeof( disk_inode ) * MAX_FILES_PER_PART ) ), SECTOR_SIZE );
    uint32_t used_sects = boot_sector_sects + super_block_sects + inode_bitmap_sects + inode_table_sects;
    if ( part->sec_cnt < used_sects + 2 * BITS_PER_SECTOR ) {   // room for some data
        printk( "%s: %d sectors is too small for a filesystem\n", part->name, part->sec_cnt );
        return false;
    }
    uint32_t free_sects = part->sec_cnt - used_sects;

    /************** calc block bitmap's sectors ***************/
    uint32_t block_bitmap_sectors;
    block_bitmap_sectors = DIV_ROUND_UP( free_sects, BITS_PER_SECTOR );
    // block_bitmap_bit_len: availble blocks number
    uint32_t block_bitmap_bit_len = free_sects - block_bitmap_sectors;
    block_bitmap_sectors = DIV_ROUND_UP( block_bitmap_bit_len, BITS_PER_SECTOR );
    /*********************************************************/

    // init super block
    SUPER_BLOCK sb;
    sb.magic = FS_MAGIC;
    sb.sec_cnt = part->sec_cnt;
    sb.inode_cnt = MAX_FILES_PER_PART;
    sb.part_lba_base = part->start_lba;
    // TODO : lba base offset
    sb.block_bitmap_lba = sb.part_lba_base + 2;  // 0th block: boot block, 1st block: super block
    sb.block_bitmap_sectors = block_bitmap_sectors;

    sb.inode_bitmap_lba = sb.block_bitmap_lba + sb.block_bitmap_sectors;
    sb.inode_bitmap_sectors = inode_bitmap_sects;

    sb.inode_table_lba = sb.inode_bitmap_lba + sb.inode_bitmap_sectors;
    sb.inode_table_sectors = inode_table_sects;

    sb.data_start_lba = sb.inode_table_lba + sb.inode_table_sectors;
    sb.root_inode_no = 0;
    sb.dir_entry_size = sizeof( DIR_ENTRY );

    printk( "%s info:\n", part->name );
    printk( "   magic:0x%x\n   part_lba_base:0x%x\n   all_sectors:0x%x\n   "
            "inode_cnt:0x%x\n   block_bitmap_lba:0x%x\n   "
            "block_bitmap_sectors:0x%x\n   inode_bitmap_lba:0x%x\n   "
            "inode_bitmap_sectors:0x%x\n   inode_table_lba:0x%x\n   "
            "inode_table_sectors:0x%x\n   data_start_lba:0x%x\n",
            sb.magic, sb.part_lba_base, sb.sec_cnt, sb.inode_cnt, sb.block_bitmap_lba, sb.block_bitmap_sectors, sb.inode_bitmap_lba, sb.inode_bitmap_sectors, sb.inode_table_lba,
            sb.inode_table_sectors, sb.data_start_lba );

    PDISK hd = part->my_disk;
    /*******************************
     * 1 write super block to 1th sectors *
     ******************************/
    block_write( hd, part->start_lba + 1, &sb, 1 );
    printk( "   super_block_lba:0x%x\n", part->start_lba + 1 );

    // get buf size
    uint32_t buf_size = ( sb.block_bitmap_sectors >= sb.inode_bitmap_sectors ? sb.block_bitmap_sectors : sb.inode_bitmap_sectors );
    buf_size = ( buf_size >= sb.inode_table_sectors ? buf_size : sb.inode_table_sectors ) * SECTOR_SIZE;
    uint8_t* buf = ( uint8_t* )kmalloc( buf_size );  // zero set memory
    if ( buf == NULL ) {
        PANIC( "partition_format: out of memory" );
    }

    /**************************************
     * 2 init block bitmap and write to sb.block_bitmap_lba *
     *************************************/
    // init block_bitmap
    buf[ 0 ] |= 0x01;  // 0th block reserved to / (root dir)
    uint32_t block_bitmap_last_byte = block_bitmap_bit_len / 8;
    uint8_t block_bitmap_last_bit = block_bitmap_bit_len % 8;
    uint32_t last_size = SECTOR_SIZE - ( block_bitmap_last_byte % SECTOR_SIZE );  // last_size: the remain size of last sector

    // 1 we declare the part which out of the block bitmap range is used
    // (set bit from last bitmap to sector end as 1)
    memset( &buf[ block_bitmap_last_byte ], 0xff, last_size );

    // 2 reset the valid bits in last byte (bits 0 .. last_bit - 1) as 0;
    // bit last_bit would be the block just past the partition
    uint8_t bit_idx = 0;
    while ( bit_idx < block_bitmap_last_bit ) {
        buf[ block_bitmap_last_byte ] &= ~( 1 << bit_idx++ );
    }
    block_write( hd, sb.block_bitmap_lba, buf, sb.block_bitmap_sectors );

    /***************************************
     * 3 init inode bitmap and write to sb.inode_bitmap_lba *
     ***************************************/
    memset( buf, 0, buf_size );
    buf[ 0 ] |= 0x1;  // 0th inode: used by root dir
    /* 4096 inode in inode_table. inode_bitmap occupy 1 sector
       i.e. inode_bitmap_sectors==1
       so we don't need to deal the more used bit like block_bitmap
     */
    block_write( hd, sb.inode_bitmap_lba, buf, sb.inode_bitmap_sectors );

    /***************************************
     * 4 init inode array and write to sb.inode_table_lba *
     ***************************************/
    /* write inode_table 0th table (root dir)*/
    // set buf as 0 and ensure inode is empty
    memset( buf, 0, buf_size );
    disk_inode* i = ( disk_inode* )buf;
    i->i_size = sb.dir_entry_size * 2;      // . and .. dir
    i->i_number = 0;                        // root dir is the 0th inode
    i->i_sectors[ 0 ] = sb.data_start_lba;  // 0th data block
    block_write( hd, sb.inode_table_lba, buf, sb.inode_table_sectors );

    /***************************************
     * 5 init root dir and write to sb.data_start_lba
     ***************************************/
    // write . and ..
    memset( buf, 0, buf_size );
    DIR_ENTRY* p_de = ( DIR_ENTRY* )buf;

    // init . dir
    memcpy( p_de->filename, ".", 1 );
    p_de->i_no = 0;
    p_de->f_type = FT_DIRECTORY;
    p_de++;

    // init .. dir
    memcpy( p_de->filename, "..", 2 );
    p_de->i_no = 0;  // root's parent dir is root
    p_de->f_type = FT_DIRECTORY;

    // sb.data_start_lba contains root dir tables
    block_write( hd, sb.data_start_lba, buf, 1 );

    printk( "   root_dir_lba:0x%x\n", sb.data_start_lba );
    printk( "%s format done\n", part->name );
    kfree( buf );
    return true;
}

/* Copy the first component of pathname to name_res (a MAX_FILE_NAME_LEN
 * buffer, always NUL-terminated; longer names are cut, path_ok rejects
 * them), return the rest of the path or NULL at the end. */
char* path_parse( char* pathname, char* name_res ) {
    uint32_t name_length = 0;
    if ( pathname[ 0 ] == '/' ) {  // parse and skip root directory
        while ( *( ++pathname ) == '/' )
            ;
    }

    while ( *pathname != '/' && *pathname != 0 ) {
        if ( name_length < MAX_FILE_NAME_LEN - 1 ) {
            name_res[ name_length++ ] = *pathname;
        }
        pathname++;
    }
    name_res[ name_length ] = 0;

    if ( pathname[ 0 ] == 0 ) {
        return NULL;
    }
    return pathname;
}

// get the path depth
int32_t path_depth_cnt( char* pathname ) {
    ASSERT( pathname != NULL );
    char* p = pathname;
    char name[ MAX_FILE_NAME_LEN ];
    uint32_t depth = 0;

    // parse each depth name
    p = path_parse( p, name );
    while ( name[ 0 ] ) {
        depth++;
        memset( name, 0, MAX_FILE_NAME_LEN );
        if ( p ) {  // deal until pathname ends
            p = path_parse( p, name );
        }
    }
    return depth;
}

/* Syscalls take absolute paths, shorter than MAX_PATH_LEN, whose components
 * fit in a directory entry (MAX_FILE_NAME_LEN - 1 chars plus NUL). */
static bool path_ok( const char* pathname ) {
    uint32_t len, component = 0;
    if ( pathname == NULL || pathname[ 0 ] != '/' ) {
        printk( "%s: not an absolute path\n", pathname == NULL ? "(null)" : pathname );
        return false;
    }
    for ( len = 0; pathname[ len ] != 0; len++ ) {
        if ( len >= MAX_PATH_LEN - 1 ) {
            printk( "path too long\n" );
            return false;
        }
        if ( pathname[ len ] == '/' ) {
            component = 0;
        } else if ( ++component > MAX_FILE_NAME_LEN - 1 ) {
            printk( "%s: file name longer than %d characters\n", pathname, MAX_FILE_NAME_LEN - 1 );
            return false;
        }
    }
    return true;
}

// search file pathname, return inode if found, otherwise return -1
static int search_file( const char* pathname, PPATH_SEARCH_RECORD searched_record ) {
    // root directory case
#if 0
    char* root_dir_match_table[] = {"/", "/.", "/.."};
    int rdir_idx = 0;
    for ( rdir_idx = 0; rdir_idx < sizeof( root_dir_match_table ) / sizeof( char* ); rdir_idx++ ) {
        if ( !strcmp( pathname, root_dir_match_table[ rdir_idx ] ) ) {
            searched_record->parent_dir = &root_dir;
            searched_record->file_type = FT_DIRECTORY;
            searched_record->searched_path[ 0 ] = 0;  // empty path
            printk("ohhhhhhhhhh\n");
            return 0;
        }
    }
#endif
    if (!strcmp(pathname, "/") || !strcmp(pathname, "/..") || !strcmp(pathname, "/.")) {
        searched_record->parent_dir = &root_dir;
        searched_record->file_type = FT_DIRECTORY;
        searched_record->searched_path[ 0 ] = 0;  // empty path
        return 0;
    }

    uint32_t path_len = strlen( pathname );

    // ensure absolute pathname
    ASSERT( pathname[ 0 ] == '/' && path_len > 1 && path_len < MAX_PATH_LEN );
    char* sub_path = ( char* )pathname;
    PDIR parent_dir = &root_dir;
    DIR_ENTRY dir_e;

    // record each depth's path name
    char name[ MAX_FILE_NAME_LEN ] = {0};

    searched_record->parent_dir = parent_dir;
    searched_record->file_type = FT_UNKNOWN;
    uint32_t parent_inode_no = 0;

    sub_path = path_parse( sub_path, name );
    while ( name[ 0 ] ) {
        ASSERT( strlen( searched_record->searched_path ) < 512 );

        // append to searched_path
        strcat( searched_record->searched_path, "/" );
        strcat( searched_record->searched_path, name );
        // find name file in parent_dir
        if ( search_dir_entry( cur_part, parent_dir, name, &dir_e ) ) {
            memset( name, 0, MAX_FILE_NAME_LEN );
            // deal sub_path to end
            if ( sub_path ) {
                sub_path = path_parse( sub_path, name );
            }

            if ( FT_DIRECTORY == dir_e.f_type ) {  // directory
                parent_inode_no = parent_dir->inode->i_number;
                dir_close( parent_dir );
                parent_dir = dir_open( cur_part, dir_e.i_no );  // update open parent dir
                searched_record->parent_dir = parent_dir;
                continue;
            } else if ( FT_REGULAR == dir_e.f_type ) {  // ordinary file
                searched_record->file_type = FT_REGULAR;
                return dir_e.i_no;
            }
        } else {
            // couldn't find
            // reserve parent_dir open
            return -1;
        }
    }
    // the end path is directory
    dir_close( searched_record->parent_dir );

    // store parent dir
    searched_record->parent_dir = dir_open( cur_part, parent_inode_no );
    searched_record->file_type = FT_DIRECTORY;
    return dir_e.i_no;
}

// open/create file
// return fd number (success)
// return -1 (fail)
int32_t sys_open( const char* pathname, uint8_t flags ) {
    if ( !path_ok( pathname ) || ( flags & ~( O_WRONLY | O_RDWR | O_CREAT ) ) ) {
        return -1;
    }
    // can't open dir
    if ( pathname[ strlen( pathname ) - 1 ] == '/' ) {
        printk( "can`t open a directory %s\n", pathname );
        return -1;
    }
    int32_t fd = -1;  // default cannot find

    PATH_SEARCH_RECORD searched_record;
    memset( &searched_record, 0, sizeof( PATH_SEARCH_RECORD ) );

    /* record dir depth */
    uint32_t pathname_depth = path_depth_cnt( ( char* )pathname );

    /* search file */
    int inode_no = search_file( pathname, &searched_record );
    bool found = inode_no != -1 ? true : false;

    if ( searched_record.file_type == FT_DIRECTORY ) {
        printk( "Can`t open a direcotry with open(), use opendir() instead\n" );
        dir_close( searched_record.parent_dir );
        return -1;
    }

    uint32_t path_searched_depth = path_depth_cnt( searched_record.searched_path );

    /* judge pathname exists */
    if ( pathname_depth != path_searched_depth ) {  // some path not exist
        printk( "cannot access %s: Not a directory, subpath %s is`t exist\n", pathname, searched_record.searched_path );
        dir_close( searched_record.parent_dir );
        return -1;
    }

    if ( !found && !( flags & O_CREAT ) ) {
        printk( "in path %s, file %s is`t exist\n", searched_record.searched_path, ( strrchr( searched_record.searched_path, '/' ) + 1 ) );
        dir_close( searched_record.parent_dir );
        return -1;
    } else if ( found && flags & O_CREAT ) {  // exist can't create
        printk( "%s has already exist!\n", pathname );
        dir_close( searched_record.parent_dir );
        return -1;
    }
    switch ( flags & O_CREAT ) {
    case O_CREAT:
        fd = file_create( searched_record.parent_dir, ( strrchr( pathname, '/' ) + 1 ), flags );
        dir_close( searched_record.parent_dir );
        break;
    default:
        /* exist file:
         * O_RDONLY,O_WRONLY,O_RDWR */
        fd = file_open( inode_no, flags );
        dir_close( searched_record.parent_dir );
    }

    // here fd is pcb->fd_table index
    // not global file_table index
    return fd;
}

// convert a process's fd to its global file table index,
// return -1 if the fd isn't open
static int32_t fd_local2global( int32_t local_fd ) {
    if ( local_fd < 0 || local_fd >= MAX_FILES_OPEN_PER_PROC ) {
        return -1;
    }
    int32_t global_fd = running_thread()->fd_table[ local_fd ];
    if ( global_fd < 0 || global_fd >= MAX_FILE_OPEN || file_table[ global_fd ].fd_kind == FILE_FREE ) {
        return -1;
    }
    return global_fd;
}

// close fd file
// return -1 if fail, 0 if success
int32_t sys_close( int32_t fd ) {
    int32_t ret = -1;  // default fail
    int32_t _fd = fd_local2global( fd );
    if ( _fd != -1 ) {
        running_thread()->fd_table[ fd ] = -1;  // make fd slot
        ret = file_put( _fd );
    }
    return ret;
}

/* Make newfd point where oldfd does (closing newfd first): how the shell
 * redirects a program's input and output. Returns newfd, -1 on error. */
int32_t sys_dup2( int32_t oldfd, int32_t newfd ) {
    int32_t _fd = fd_local2global( oldfd );
    if ( _fd == -1 || newfd < 0 || newfd >= MAX_FILES_OPEN_PER_PROC ) {
        return -1;
    }
    if ( newfd != oldfd ) {
        sys_close( newfd );     // if it is open
        file_dup( _fd );
        running_thread()->fd_table[ newfd ] = _fd;
    }
    return newfd;
}

/* The console's foreground process group; 0 if there is none, or none of
 * its processes is left (e.g. the shell that had it exited). */
static int32_t console_foreground( void ) {
    int32_t foreground = tty_foreground();
    if ( foreground != 0 && !signal_send_group( foreground, 0 ) ) {
        tty_set_foreground( 0 );
        foreground = 0;
    }
    return foreground;
}

/* The console's foreground group, through an fd open on the console. */
int32_t sys_tcgetpgrp( int32_t fd ) {
    int32_t _fd = fd_local2global( fd );
    if ( _fd == -1 || file_table[ _fd ].fd_kind != FILE_CONSOLE ) {
        return -1;
    }
    return console_foreground();
}

/* Make pgid (an existing group) the console's foreground group. */
int32_t sys_tcsetpgrp( int32_t fd, int32_t pgid ) {
    int32_t _fd = fd_local2global( fd );
    if ( _fd == -1 || file_table[ _fd ].fd_kind != FILE_CONSOLE || pgid <= 0
            || !signal_send_group( pgid, 0 ) ) {
        return -1;
    }
    tty_set_foreground( pgid );
    return 0;
}

/* A new pipe: fds[0] reads, fds[1] writes. 0, or -1 if out of memory or
 * fds. */
int32_t sys_pipe( int32_t fds[ 2 ] ) {
    struct pipe* p = pipe_create();
    if ( p == NULL ) {
        return -1;
    }
    int32_t ends[ 2 ] = { -1, -1 };
    int32_t local[ 2 ] = { -1, -1 };
    int i;
    for ( i = 0; i < 2; i++ ) {
        ends[ i ] = get_free_slot_in_global();
        if ( ends[ i ] == -1 ) {
            break;
        }
        file_table[ ends[ i ] ].fd_kind = FILE_PIPE;
        file_table[ ends[ i ] ].fd_pipe = p;
        file_table[ ends[ i ] ].fd_flag = i == 0 ? O_RDONLY : O_WRONLY;
        file_table[ ends[ i ] ].fd_refs = 1;
        file_table[ ends[ i ] ].fd_pos = 0;
        local[ i ] = pcb_fd_install( ends[ i ] );
        if ( local[ i ] == -1 ) {
            break;
        }
    }
    if ( local[ 1 ] == -1 ) {   // undo; closing the ends frees the pipe
        for ( i = 0; i < 2; i++ ) {
            if ( local[ i ] != -1 ) {
                running_thread()->fd_table[ local[ i ] ] = -1;
            }
            if ( ends[ i ] != -1 ) {
                file_put( ends[ i ] );
            } else {
                pipe_close( p, i == 1 );
            }
        }
        return -1;
    }
    fds[ 0 ] = local[ 0 ];
    fds[ 1 ] = local[ 1 ];
    return 0;
}

/*  write count bytes from buf to fd
    return written bytes if success
    return -1 if fail
    */
int32_t sys_write( int32_t fd, const void* buf, uint32_t count ) {
    int32_t _fd = fd_local2global( fd );
    if ( _fd == -1 ) {
        return -1;
    }
    PFILE wr_file = &file_table[ _fd ];
    if ( wr_file->fd_kind == FILE_CONSOLE ) {
        console_put_bytes( buf, count );
        return count;
    }
    if ( wr_file->fd_kind == FILE_PIPE ) {
        return wr_file->fd_flag & O_WRONLY ? pipe_write( wr_file->fd_pipe, buf, count ) : -1;
    }
    if ( wr_file->fd_flag & O_WRONLY || wr_file->fd_flag & O_RDWR ) {
        return file_write( wr_file, buf, count );
    } else {
        console_put_str( "sys_write: not allowed to write file without flag O_RDWR or O_WRONLY\n" );
        return -1;
    }
}

/* From the console: waits for one character, then takes what else has
 * been typed, up to count. Ctrl-D is the end of the input: a read that
 * meets it first gives 0; one that meets it later stops there, and the
 * next read gives 0.
 *
 * Only the foreground process group may read (if there is one): another
 * process gets SIGTTIN, which stops its group, and reads again once
 * continued (ERESTART). If it ignores or blocks SIGTTIN, or init adopted
 * it (no shell is there to continue it), the read fails. */
static bool console_eof_pending;

static int32_t console_read( char* buf, uint32_t count ) {
    struct task_struct* cur = running_thread();
    int32_t foreground = console_foreground();
    if ( foreground != 0 && cur->pgid != foreground ) {
        if ( cur->parent_pid == INIT_PID || signal_ignored_or_blocked( cur, SIGTTIN ) ) {
            return -1;
        }
        signal_send_group( cur->pgid, SIGTTIN );
        return ERESTART;
    }
    if ( count == 0 ) {
        return 0;
    }
    if ( console_eof_pending ) {
        console_eof_pending = false;
        return 0;
    }
    int32_t got = tty_getchar();
    if ( got < 0 ) {
        return got;     // ERESTART
    }
    char c = got;
    if ( c == TTY_CTRL( 'd' ) ) {
        return 0;
    }
    uint32_t n = 0;
    buf[ n++ ] = c;
    while ( n < count && tty_poll( &c ) ) {
        if ( c == TTY_CTRL( 'd' ) ) {
            console_eof_pending = true;
            break;
        }
        buf[ n++ ] = c;
    }
    return n;
}

// read count bytes from fd file to buf: 0 at the end, -1 on error
int32_t sys_read( int32_t fd, void* buf, uint32_t count ) {
    int32_t _fd = fd_local2global( fd );
    if ( buf == NULL || _fd == -1 ) {
        return -1;
    }
    PFILE file = &file_table[ _fd ];
    switch ( file->fd_kind ) {
    case FILE_CONSOLE:
        return console_read( buf, count );
    case FILE_PIPE:
        return file->fd_flag & O_WRONLY ? -1 : pipe_read( file->fd_pipe, buf, count );
    default:
        return file_read( file, buf, count );
    }
}

void sys_putchar(char target_char) {
    console_put_char(target_char);
}

// get fd file size
int32_t sys_getsize( int32_t fd ) {
    int32_t _fd = fd_local2global( fd );
    if ( _fd == -1 ) {
        return -1;
    }
    PFILE pf = &file_table[ _fd ];
    if ( pf->fd_kind != FILE_INODE ) {
        return -1;
    }
    int32_t size = ( int32_t )pf->fd_inode->i_size;
    return size;
}

// reset offset pointer of fd
int32_t sys_lseek( int32_t fd, int32_t offset, uint8_t whence ) {
    int32_t _fd = fd_local2global( fd );
    if ( _fd == -1 || whence < SEEK_SET || whence > SEEK_END
            || file_table[ _fd ].fd_kind != FILE_INODE ) {   // not on the console or a pipe
        return -1;
    }
    PFILE pf = &file_table[ _fd ];
    int32_t new_pos = 0;
    int32_t file_size = ( int32_t )pf->fd_inode->i_size;  // get file size
    switch ( whence ) {
    // SEEK_SET : file_head + offset
    case SEEK_SET:
        new_pos = offset;
        break;

    // SEEK_CUR : current pos + offset
    case SEEK_CUR:
        new_pos = ( int32_t )pf->fd_pos + offset;
        break;

    // SEEK_END file size + offset
    case SEEK_END:  // offset is negative
        new_pos = file_size + offset;
    }
    if ( new_pos < 0 || new_pos > file_size ) {  // anywhere in the file, or at its end
        return -1;
    }
    pf->fd_pos = new_pos;
    return pf->fd_pos;
}

// delete file(except dir), return 0 if success, otherwise return -1
int32_t sys_unlink( const char* pathname ) {
    if ( !path_ok( pathname ) ) {
        return -1;
    }

    // find file first
    PATH_SEARCH_RECORD searched_record;
    memset( &searched_record, 0, sizeof( PATH_SEARCH_RECORD ) );
    int inode_no = search_file( pathname, &searched_record );
    if ( inode_no == 0 ) {      // "/", "/.", "/.." and the like
        printk( "cannot unlink the root directory\n" );
        dir_close( searched_record.parent_dir );
        return -1;
    }
    if ( inode_no == -1 ) {
        printk( "file %s not found!\n", pathname );
        dir_close( searched_record.parent_dir );
        return -1;
    }
    if ( searched_record.file_type == FT_DIRECTORY ) {
        printk( "cannot delete a direcotry with unlink(), use rmdir() to instead!\n" );
        dir_close( searched_record.parent_dir );
        return -1;
    }

    // check file_table, cannot delete if used
    uint32_t file_idx = 0;
    while ( file_idx < MAX_FILE_OPEN ) {
        if ( file_table[ file_idx ].fd_inode != NULL && ( uint32_t )inode_no == file_table[ file_idx ].fd_inode->i_number ) {
            break;
        }
        file_idx++;
    }
    if ( file_idx < MAX_FILE_OPEN ) {
        dir_close( searched_record.parent_dir );
        printk( "file %s is in use, not allow to delete!\n", pathname );
        return -1;
    }
    ASSERT( file_idx == MAX_FILE_OPEN );

    // buffer, provide up to 2 sectors size
    void* io_buf = kmalloc( SECTOR_SIZE + SECTOR_SIZE );
    if ( io_buf == NULL ) {
        dir_close( searched_record.parent_dir );
        printk( "sys_unlink: malloc for io_buf failed\n" );
        return -1;
    }

    PDIR parent_dir = searched_record.parent_dir;
    delete_dir_entry( cur_part, parent_dir, inode_no, io_buf );
    inode_release( cur_part, inode_no );
    kfree( io_buf );
    dir_close( searched_record.parent_dir );
    return 0;  // success
}

// create directory, return 0 if success, otherwise return -1
int32_t sys_mkdir( const char* pathname ) {
    if ( !path_ok( pathname ) ) {
        return -1;
    }
    uint8_t rollback_step = 0;  // roll back state
    void* io_buf = kmalloc( SECTOR_SIZE * 2 );
    if ( io_buf == NULL ) {
        printk( "sys_mkdir: kmalloc for io_buf failed\n" );
        return -1;
    }

    PATH_SEARCH_RECORD searched_record;
    memset( &searched_record, 0, sizeof( PATH_SEARCH_RECORD ) );
    int inode_no = -1;
    inode_no = search_file( pathname, &searched_record );
    if ( inode_no != -1 ) {  // if find the same named file or dir, return false
        printk( "sys_mkdir: file or directory %s exist!\n", pathname );
        rollback_step = 1;
        goto rollback;
    } else {
        // find the last directory or the middle path isn't exist
        uint32_t pathname_depth = path_depth_cnt( ( char* )pathname );
        uint32_t path_searched_depth = path_depth_cnt( searched_record.searched_path );
        if ( pathname_depth != path_searched_depth ) {  // mid dir isn't exist
            printk( "sys_mkdir: cannot access %s, subpath %s isn't exist\n", pathname, searched_record.searched_path );
            rollback_step = 1;
            goto rollback;
        }
    }

    PDIR parent_dir = searched_record.parent_dir;
    /* dir name may has the last char '/', better use searched_record.searched_path, which has no '/' */
    char* dirname = strrchr( searched_record.searched_path, '/' ) + 1;

    inode_no = inode_bitmap_alloc( cur_part );
    if ( inode_no == -1 ) {
        printk( "sys_mkdir: allocate inode failed\n" );
        rollback_step = 1;
        goto rollback;
    }

    INODE new_dir_inode;
    inode_init( inode_no, &new_dir_inode );

    uint32_t block_bitmap_idx = 0;  // 用来记录block对应于block_bitmap中的索引
    int32_t block_lba = -1;
    /* 为目录分配一个块,用来写入目录.和.. */
    block_lba = block_bitmap_alloc( cur_part );
    if ( block_lba == -1 ) {
        printk( "sys_mkdir: block_bitmap_alloc for create directory failed\n" );
        rollback_step = 2;
        goto rollback;
    }
    new_dir_inode.i_sectors[ 0 ] = block_lba;
    // sync block
    block_bitmap_idx = block_lba - cur_part->sb->data_start_lba;
    ASSERT( block_bitmap_idx != 0 );
    bitmap_sync( cur_part, block_bitmap_idx, BLOCK_BITMAP );

    // write dir entry of . and ..
    memset( io_buf, 0, SECTOR_SIZE * 2 );  // clear io_buf
    PDIR_ENTRY p_de = ( PDIR_ENTRY )io_buf;

    // init . dir
    memcpy( p_de->filename, ".", 1 );
    p_de->i_no = inode_no;
    p_de->f_type = FT_DIRECTORY;

    p_de++;
    // init .. dir
    memcpy( p_de->filename, "..", 2 );
    p_de->i_no = parent_dir->inode->i_number;
    p_de->f_type = FT_DIRECTORY;
    block_write( cur_part->my_disk, new_dir_inode.i_sectors[ 0 ], io_buf, 1 );

    new_dir_inode.i_size = 2 * cur_part->sb->dir_entry_size;

    // add self dir entry in parent dir entry table
    DIR_ENTRY new_dir_entry;
    memset( &new_dir_entry, 0, sizeof( DIR_ENTRY ) );
    create_dir_entry( dirname, inode_no, FT_DIRECTORY, &new_dir_entry );
    memset( io_buf, 0, SECTOR_SIZE * 2 );                           // clear io_buf
    if ( !sync_dir_entry( parent_dir, &new_dir_entry, io_buf ) ) {  // sync block_bitmap to disk
        printk( "sys_mkdir: sync_dir_entry to disk failed!\n" );
        rollback_step = 2;
        goto rollback;
    }

    // sync parent inode to the disk
    memset( io_buf, 0, SECTOR_SIZE * 2 );
    inode_sync( cur_part, parent_dir->inode, io_buf );

    // sync this new dir inode to the disk
    memset( io_buf, 0, SECTOR_SIZE * 2 );
    inode_sync( cur_part, &new_dir_inode, io_buf );

    // sync inode bitmap to the disk
    bitmap_sync( cur_part, inode_no, INODE_BITMAP );

    kfree( io_buf );

    // close parent dir
    dir_close( searched_record.parent_dir );
    return 0;

// if fail in one of the above steps, roll back to recover the resource
rollback:
    switch ( rollback_step ) {
    case 2:
        // fail to create new inode, recover inode number in inode bitmap
        bitmap_set( &cur_part->inode_bitmap, inode_no, 0 );
    case 1:
        dir_close( searched_record.parent_dir );
        break;
    }
    kfree( io_buf );
    return -1;
}

// open dir
// return dir pointer if success
// return NULL if fail
/* Directory handles given to user space by opendir. Each belongs to the
 * process that opened it: a forked child gets a copy of the pointer, and
 * letting it close the parent's handle would free kernel memory twice.
 * Handles a process still holds are closed when it exits. */
static list open_dir_handles;

static bool dir_handle_ok( PDIR dir ) {
    // compares addresses only, so a bogus pointer is rejected without a read
    return dir != NULL && elem_find( &open_dir_handles, &dir->handle_tag )
           && dir->owner_pid == running_thread()->pid;
}

PDIR sys_opendir( const char* name ) {
    if ( !path_ok( name ) ) {
        return NULL;
    }

    // check path existence
    PATH_SEARCH_RECORD searched_record;
    memset( &searched_record, 0, sizeof( PATH_SEARCH_RECORD ) );
    int inode_no = search_file( name, &searched_record );
    PDIR ret = NULL;
    if ( inode_no == -1 ) {
        // if dir not find, prompt the nonexistent dir path
        printk( "In %s, sub path %s not exist\n", name, searched_record.searched_path );
    } else {
        if ( searched_record.file_type == FT_REGULAR ) {
            printk( "%s is a regular file!\n", name );
        }else if ( searched_record.file_type == FT_DIRECTORY ) {
            // a DIR of its own even for "/": root_dir's position is shared
            ret = dir_open( cur_part, inode_no );
            ret->owner_pid = running_thread()->pid;
            list_append( &open_dir_handles, &ret->handle_tag );
        }
    }
    dir_close( searched_record.parent_dir );
    return ret;
}

// return 0 if successfully close dir
// return -1 if fail
int32_t sys_closedir( PDIR dir ) {
    if ( !dir_handle_ok( dir ) ) {
        return -1;
    }
    list_remove( &dir->handle_tag );
    dir_close( dir );
    return 0;
}

// close every directory handle that process pid still holds
void close_dir_handles( int32_t pid ) {
    list_elem* elem = open_dir_handles.head.next;
    while ( elem != &open_dir_handles.tail ) {
        list_elem* next = elem->next;
        PDIR dir = elem2entry( DIR, handle_tag, elem );
        if ( dir->owner_pid == pid ) {
            list_remove( elem );
            dir_close( dir );
        }
        elem = next;
    }
}

// read one of the dir_entry of dir
// return NULL if fail
// copy the next entry of dir to out: 0 if there was one, -1 at the end
int32_t sys_readdir( PDIR dir, PDIR_ENTRY out ) {
    if ( !dir_handle_ok( dir ) || out == NULL ) {
        return -1;
    }
    PDIR_ENTRY dir_e = dir_read( dir );
    if ( dir_e == NULL ) {
        return -1;
    }
    memcpy( out, dir_e, sizeof( DIR_ENTRY ) );
    return 0;
}

// reset dir_pos of dir entry as 0
void sys_rewinddir( PDIR dir ) {
    if ( dir_handle_ok( dir ) ) {
        dir->dir_pos = 0;
    }
}

// remove empty dir
// return 0 if success, otherwise return -1 if fail
int32_t sys_rmdir( const char* pathname ) {
    if ( !path_ok( pathname ) ) {
        return -1;
    }
    // check exist
    PATH_SEARCH_RECORD searched_record;
    memset( &searched_record, 0, sizeof( PATH_SEARCH_RECORD ) );
    int inode_no = search_file( pathname, &searched_record );
    int retval = -1;  // default fail
    if ( inode_no == 0 ) {
        printk( "cannot remove the root directory\n" );
    } else if ( inode_no == -1 ) {
        printk( "In %s, sub path %s not exist\n", pathname, searched_record.searched_path );
    } else {
        if ( searched_record.file_type == FT_REGULAR ) {
            printk( "%s is a regular file!\n", pathname );
        } else {
            PDIR dir = dir_open( cur_part, inode_no );
            if ( !dir_is_empty( dir ) ) {
                printk( "dir %s is not empty, cannot delete a nonempty directory!\n", pathname );
            } else {
                if ( !dir_remove( searched_record.parent_dir, dir ) ) {
                    retval = 0;
                }
            }
            dir_close( dir );
        }
    }
    dir_close( searched_record.parent_dir );
    return retval;
}

// get parent dir inode
// TODO : note io_buf should larger than a sector size
static uint32_t get_parent_dir_inode_nr( uint32_t child_inode_nr, void* io_buf ) {
    PINODE child_dir_inode = inode_open( cur_part, child_inode_nr );
    // 0th dir entry .
    // 1th dir entry ..
    // get parent inode from dir ..
    uint32_t block_lba = child_dir_inode->i_sectors[ 0 ];
    ASSERT( block_lba >= cur_part->sb->data_start_lba );
    inode_close( child_dir_inode );
    block_read( cur_part->my_disk, block_lba, io_buf, 1 );
    PDIR_ENTRY dir_e = ( PDIR_ENTRY )io_buf;

    ASSERT( dir_e[ 1 ].i_no < 4096 && dir_e[ 1 ].f_type == FT_DIRECTORY );
    return dir_e[ 1 ].i_no;
}

// get c_inode_nr dir name in the parent p_inode_nr dir
// return 0 and store name to io_buf if success
// return -1 if fail
// TODO : io_buf length check
static int get_child_dir_name( uint32_t p_inode_nr, uint32_t c_inode_nr, char* path, void* io_buf ) {
    PINODE parent_dir_inode = inode_open( cur_part, p_inode_nr );
    // store blocks address to all_blocks
    uint8_t block_idx = 0;
    uint32_t all_blocks[ 140 ] = {0}, block_cnt = 12;
    while ( block_idx < 12 ) {
        all_blocks[ block_idx ] = parent_dir_inode->i_sectors[ block_idx ];
        block_idx++;
    }
    if ( parent_dir_inode->i_sectors[ 12 ] ) {
        block_read( cur_part->my_disk, parent_dir_inode->i_sectors[ 12 ], all_blocks + 12, 1 );
        block_cnt = 140;
    }
    inode_close( parent_dir_inode );

    PDIR_ENTRY dir_e = ( PDIR_ENTRY )io_buf;
    uint32_t dir_entry_size = cur_part->sb->dir_entry_size;
    uint32_t dir_entrys_per_sec = ( 512 / dir_entry_size );
    block_idx = 0;

    while ( block_idx < block_cnt ) {
        if ( all_blocks[ block_idx ] ) {
            block_read( cur_part->my_disk, all_blocks[ block_idx ], io_buf, 1 );
            uint8_t dir_e_idx = 0;
            while ( dir_e_idx < dir_entrys_per_sec ) {
                if ( ( dir_e + dir_e_idx )->i_no == c_inode_nr ) {
                    strcat( path, "/" );
                    strcat( path, ( dir_e + dir_e_idx )->filename );
                    return 0;
                }
                dir_e_idx++;
            }
        }
        block_idx++;
    }
    return -1;
}

// store current absolute path to buf.
// buf : buffer
// size : given buffer length
// return NULL if fail
char* sys_getcwd( char* buf, uint32_t size ) {
    // TODO : size check and buf zero check
    // if buf is NULL, system should alloc path buffer memory and return addresss

    if ( buf == NULL || size == 0 ) {
        return NULL;
    }

    struct task_struct* cur_thread = running_thread();
    int32_t parent_inode_nr = 0;
    int32_t child_inode_number = cur_thread->cwd_inode_number;
    ASSERT( child_inode_number >= 0 && child_inode_number < 4096 );  // maximum support 4096 inodes
    // return / if root directory ( i.e. inode==0)
    if ( child_inode_number == 0 ) {
        if ( size < 2 )
            return NULL;
        buf[ 0 ] = '/';
        buf[ 1 ] = 0;
        return buf;
    }

    void* io_buf = kmalloc( SECTOR_SIZE );
    if ( io_buf == NULL ) {
        return NULL;
    }

    memset( buf, 0, size );
    char full_path_reverse[ MAX_PATH_LEN ] = {0};  // buffer

    // iterater from child to parent until the root dir ( inode ==0 )

    while ( ( child_inode_number ) ) {
        parent_inode_nr = get_parent_dir_inode_nr( child_inode_number, io_buf );
        if ( get_child_dir_name( parent_inode_nr, child_inode_number, full_path_reverse, io_buf ) == -1 ) {
            kfree( io_buf );
            return NULL;
        }
        child_inode_number = parent_inode_nr;
    }
    if ( strlen( full_path_reverse ) >= size ) {     // doesn't fit, with the NUL
        kfree( io_buf );
        return NULL;
    }

    // we should reverse the full_path_reverse.
    // in full_path_reverse, child dir is in font of parent dir
    char* last_slash;
    while ( ( last_slash = strrchr( full_path_reverse, '/' ) ) ) {
        uint16_t len = strlen( buf );
        strcpy( buf + len, last_slash );
        *last_slash = 0;
    }
    kfree( io_buf );
    return buf;
}

// change current dir to path
int32_t sys_chdir( const char* path ) {
    int32_t ret = -1;
    if ( !path_ok( path ) ) {
        return -1;
    }
    PATH_SEARCH_RECORD searched_record;
    memset( &searched_record, 0, sizeof( PATH_SEARCH_RECORD ) );
    int inode_no = search_file( path, &searched_record );
    if ( inode_no != -1 ) {
        if ( searched_record.file_type == FT_DIRECTORY ) {
            running_thread()->cwd_inode_number = inode_no;
            ret = 0;
        } else {
            printk( "sys_chdir: %s is regular file or other!\n", path );
        }
    } else {
        printk( "sys_chdir: Cannot find %s dir\n", path );
    }
    dir_close( searched_record.parent_dir );
    return ret;
}

// store file stat to buf
int32_t sys_stat( const char* path, PSTAT buf ) {
    if ( !path_ok( path ) || buf == NULL ) {
        return -1;
    }
    // root dir
    if ( !strcmp( path, "/" ) || !strcmp( path, "/." ) || !strcmp( path, "/.." ) ) {
        buf->st_filetype = FT_DIRECTORY;
        buf->st_ino = 0;
        buf->st_size = root_dir.inode->i_size;
        return 0;
    }

    int32_t ret = -1;
    PATH_SEARCH_RECORD searched_record;
    memset( &searched_record, 0, sizeof( PATH_SEARCH_RECORD ) );  // init
    int inode_no = search_file( path, &searched_record );
    if ( inode_no != -1 ) {
        PINODE obj_inode = inode_open( cur_part, inode_no );  // get file size
        buf->st_size = obj_inode->i_size;
        inode_close( obj_inode );
        buf->st_filetype = searched_record.file_type;
        buf->st_ino = inode_no;
        ret = 0;
    }   // not found: just -1, it's a question, not an error
    dir_close( searched_record.parent_dir );
    return ret;
}


static bool is_primary( PPARTITION part ) {
    return part >= part->my_disk->prim_parts && part < part->my_disk->prim_parts + 4;
}

void filesys_init( void ) {
    // suprt block buffer
    PSUPER_BLOCK sb_buf = ( PSUPER_BLOCK )kmalloc( SECTOR_SIZE );

    if ( sb_buf == NULL ) {
        PANIC( "alloc memory failed!" );
    }
    printk( "searching filesystem.........\n" );
    /* Every partition of every disk (but the boot disk) holds a MayOS
     * filesystem: one that doesn't is formatted. The root is the first
     * primary partition, like sdb1 on the PC. */
    PPARTITION root = NULL;
    list_elem* elem;
    for ( elem = partition_list.head.next; elem != &partition_list.tail; elem = elem->next ) {
        PPARTITION part = elem2entry( PARTITION, part_tag, elem );
        memset( sb_buf, 0, SECTOR_SIZE );
        block_read( part->my_disk, part->start_lba + 1, sb_buf, 1 );
        if ( sb_buf->magic == FS_MAGIC ) {
            printk( "%s has filesystem\n", part->name );
        } else {
            printk( "formatting %s's partition %s......\n", part->my_disk->name, part->name );
            if ( !partition_format( part ) ) {
                continue;
            }
        }
        if ( root == NULL || ( is_primary( part ) && !is_primary( root ) ) ) {
            root = part;
        }
    }
    kfree( sb_buf );

    if ( root == NULL ) {
        PANIC( "filesys_init: no partition for the filesystem" );
    }
    list_traversal( &partition_list, mount_partition, ( intptr_t )root->name );

    open_root_dir( cur_part );
    list_init( &open_dir_handles );

    /* init file tabel: all free, but the console */
    memset( file_table, 0, sizeof( file_table ) );
    file_table[ CONSOLE_FILE ].fd_kind = FILE_CONSOLE;
    file_table[ CONSOLE_FILE ].fd_flag = O_RDWR;
}