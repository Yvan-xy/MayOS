#ifndef MAY_FS_FILE_H
#define MAY_FS_FILE_H
#include <fs/dir.h>
#include <system.h>
#include <dev/block.h>
#include <kernel/memory.h>
#include <kernel/thread.h>
#include <stdint.h>

/* An open file: what a process's fds point at (task_struct.fd_table holds
 * indices into file_table). fork and dup2 share them; the last close
 * frees them. */
enum file_kind {
    FILE_FREE,      // an unused slot
    FILE_INODE,     // a file in the filesystem
    FILE_CONSOLE,   // the console: reads from dev/tty, writes to the screen
    FILE_PIPE,      // one end of a pipe (fd_flag O_RDONLY or O_WRONLY)
    FILE_RESERVED,  // taken by an open that hasn't filled it in yet
};

typedef struct _FILE {
    uint32_t fd_pos;   // offset starts with 0
    uint32_t fd_flag;  // operate flag
    PINODE fd_inode;   // FILE_INODE
    struct pipe* fd_pipe;   // FILE_PIPE
    uint32_t fd_refs;  // process fds pointing here
    uint8_t fd_kind;   // enum file_kind
} FILE, *PFILE;

/* file_table[CONSOLE_FILE] is the console, for good: every process starts
 * with fds 0, 1 and 2 on it. */
#define CONSOLE_FILE 0

// bitmap type
typedef enum _BITMAP_TYPE {
    INODE_BITMAP,  // inode bitmap
    BLOCK_BITMAP   // block bitmap
} BITMAP_TYPE;

#define MAX_FILE_OPEN 32  // max file open times

extern FILE file_table[ MAX_FILE_OPEN ];
int32_t inode_bitmap_alloc( PPARTITION part );
int32_t block_bitmap_alloc( PPARTITION part );
int32_t file_create( PDIR parent_dir, char* filename, uint8_t flag );
int32_t file_open( uint32_t inode_no, uint8_t flag );
int32_t file_close( PFILE file );
int32_t file_read( PFILE file, void* buf, uint32_t count );
int32_t file_write( PFILE file, const void* buf, uint32_t count );
void bitmap_sync( PPARTITION part, uint32_t bit_idx, uint8_t btmp );
int32_t get_free_slot_in_global( void );
int32_t pcb_fd_install( int32_t globa_fd_idx );
void file_dup( int32_t global_fd );     // one more fd points at it
int32_t file_put( int32_t global_fd );  // one fd fewer: file_close, and the like for other kinds
#endif
