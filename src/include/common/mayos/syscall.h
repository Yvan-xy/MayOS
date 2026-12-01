#ifndef MAYOS_SYSCALL_H
#define MAYOS_SYSCALL_H

/* System call numbers. User programs pass the number in eax and up to three
 * arguments in ebx, ecx, edx, then execute int $0x80; the result is in eax. */

#define ISR_SYSCALL 0x80

typedef enum _SYSCALL_NR {
    SYS_GETPID,
    SYS_WRITE,
    SYS_BRK,        // malloc lives in the user library, on top of brk
    SYS_FORK,
    SYS_READ,
    SYS_PUTCHAR,
    SYS_CLEAR,
    SYS_GETCWD,
    SYS_OPEN,
    SYS_CLOSE,
    SYS_LSEEK,
    SYS_UNLINK,
    SYS_MKDIR,
    SYS_OPENDIR,
    SYS_CLOSEDIR,
    SYS_CHDIR,
    SYS_RMDIR,
    SYS_READDIR,
    SYS_REWINDDIR,
    SYS_STAT,
    SYS_PS,
    SYS_EXECV,
    SYS_EXIT,
    SYS_WAIT,
    SYSCALL_COUNT
} SYSCALL_NR;

#endif
