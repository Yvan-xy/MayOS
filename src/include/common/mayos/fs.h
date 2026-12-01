#ifndef MAYOS_FS_H
#define MAYOS_FS_H

/* Filesystem definitions shared by the kernel and user programs: the
 * constants and structures that cross the syscall boundary. */

#include <stdint.h>

#define MAX_FILE_NAME_LEN   16      // a directory entry's name field, NUL included
#define MAX_PATH_LEN        512

// standard file descriptors
enum {
    FD_STDIN,
    FD_STDOUT,
    FD_STDERR,
};

// file type
typedef enum _FILE_TYPES {
    FT_UNKNOWN = 0,  // unknown file type
    FT_REGULAR,      // ordinary file
    FT_DIRECTORY,    // directory
} FILE_TYPES;

// open() flags
typedef enum _FILE_OPEN_FLAGS {
    O_RDONLY,    // read only
    O_WRONLY,    // write only
    O_RDWR,      // read write
    O_CREAT = 4  // create
} FILE_OPEN_FLAGS;

// lseek() whence
typedef enum _WHENCE {
    SEEK_SET = 1,  // offset from file head
    SEEK_CUR,      // offset from current pos
    SEEK_END       // offset from file size
} WHENCE;

// stat()
typedef struct _STAT {
    uint32_t st_ino;         // inode number
    uint32_t st_size;        // size
    FILE_TYPES st_filetype;  // file type
} STAT, *PSTAT;

// a directory entry, as stored on disk (24 bytes) and returned by readdir()
typedef struct _dir_entry {
    char filename[ MAX_FILE_NAME_LEN ];  // name, NUL-terminated (at most 15 chars)
    uint32_t i_no;                       // inode number
    uint32_t f_type;                     // FILE_TYPES
} dir_entry, DIR_ENTRY, *PDIR_ENTRY;

_Static_assert( sizeof( DIR_ENTRY ) == 24, "directory entries are 24 bytes on disk" );

// an open directory: opaque to user programs
struct _DIR;
typedef struct _DIR* PDIR;

#endif
