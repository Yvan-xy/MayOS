#ifndef MAY_FS_DIR_H
#define MAY_FS_DIR_H

#include <fs/fs.h>
#include <fs/inode.h>

// file name maximum length
#define MAX_FILE_NAME_LEN 16

// directory structure (used only in memory)
typedef struct _DIR {
    PINODE inode;
    uint32_t dir_pos;        // offset in dir
    uint8_t dir_buf[ 512 ];  // dir data buffer
    // only for handles returned by opendir: see sys_opendir
    list_elem handle_tag;
    int32_t owner_pid;
} dir, DIR, *PDIR;

// dir entry structure
// dir entry structure, as stored on disk (24 bytes)
typedef struct _dir_entry {
    char filename[ MAX_FILE_NAME_LEN ];  // name, NUL-terminated (at most 15 chars)
    uint32_t i_no;                       // inode number
    uint32_t f_type;                     // FILE_TYPES
} dir_entry, DIR_ENTRY, *PDIR_ENTRY;

_Static_assert( sizeof( DIR_ENTRY ) == 24, "directory entries are 24 bytes on disk" );

extern DIR root_dir;  // root dir
void open_root_dir( PPARTITION part );
PDIR dir_open( PPARTITION part, uint32_t inode_no );
void dir_close( PDIR dir );
bool search_dir_entry( PPARTITION part, PDIR pdir, const char* name, PDIR_ENTRY dir_e );
void create_dir_entry( char* filename, uint32_t inode_no, uint8_t file_type, PDIR_ENTRY p_de );
bool sync_dir_entry( PDIR parent_dir, PDIR_ENTRY p_de, void* io_buf );
bool delete_dir_entry( PPARTITION part, PDIR pdir, uint32_t inode_no, void* io_buf );
PDIR_ENTRY dir_read( PDIR dir );
bool dir_is_empty( PDIR dir );
int32_t dir_remove( PDIR parent_dir, PDIR child_dir );

#endif