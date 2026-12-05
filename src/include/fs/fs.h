#ifndef MAY_FS_FS_H
#define MAY_FS_FS_H

#include <system.h>
#include <dev/block.h>
#include <kernel/memory.h>
#include <kernel/thread.h>
#include <mayos/fs.h>    // the definitions user programs share

#define MAX_FILES_PER_PART  4096         // maximum file number of each partition
#define BITS_PER_SECTOR     4096         // BITS_PER_SECTOR
#define BLOCK_SIZE          SECTOR_SIZE  // block size
#define FS_MAGIC            0x19590319   // ...18 was the old 76-byte inode layout

typedef struct _PATH_SEARCH_RECORD {
    char searched_path[ MAX_PATH_LEN ];  // parent dir name
    struct _DIR* parent_dir;             // direct parent directory
    FILE_TYPES file_type;                // file type
} PATH_SEARCH_RECORD, *PPATH_SEARCH_RECORD;

#define MAX_FILE_OPEN   32

extern PPARTITION cur_part;

void filesys_init( void );
int32_t path_depth_cnt( char* pathname );
char* path_parse( char* pathname, char* name_store );
int32_t sys_open( const char* pathname, uint8_t flags );
int32_t sys_close( int32_t fd );
int32_t sys_dup2( int32_t oldfd, int32_t newfd );
int32_t sys_pipe( int32_t fds[ 2 ] );
int32_t sys_tcgetpgrp( int32_t fd );                // the console's foreground group
int32_t sys_tcsetpgrp( int32_t fd, int32_t pgid );
int32_t sys_write( int32_t fd, const void* buf, uint32_t count );
int32_t sys_read( int32_t fd, void* buf, uint32_t count );
int32_t sys_lseek( int32_t fd, int32_t offset, uint8_t whence );
int32_t sys_getsize( int32_t fd );
int32_t sys_unlink( const char* pathname );
int32_t sys_mkdir( const char* pathname );
struct _DIR* sys_opendir( const char* name );
int32_t sys_closedir( struct _DIR* dir );
void close_dir_handles( int32_t pid );
int32_t sys_readdir( struct _DIR* dir, PDIR_ENTRY out );
void sys_rewinddir( struct _DIR* dir );
int32_t sys_rmdir( const char* pathname );
char* sys_getcwd( char* buf, uint32_t size );
int32_t sys_chdir( const char* path );
int32_t sys_stat( const char* path, PSTAT buf );
void sys_putchar( char target_char );

#endif