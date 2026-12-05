#ifndef MAYOS_SYSCALL_H
#define MAYOS_SYSCALL_H

/* System call numbers. Every syscall takes up to three register-sized
 * arguments and returns one value; how they are passed is the arch's
 * (src/user/arch/<arch>/syscall_arch.h):
 *   x86      number in eax, arguments in ebx, ecx, edx, int $0x80, result in eax
 *   aarch64  number in x8, arguments in x0, x1, x2, svc #0, result in x0
 */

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
    SYS_WAITPID,
    SYS_PIPE,
    SYS_DUP2,
    SYS_MSLEEP,
    SYS_UPTIME,
    SYS_ALARM,
    SYS_KILL,
    SYS_SIGACTION,
    SYS_SIGPROCMASK,
    SYS_SIGRETURN,  // only from a signal handler's return (the user library's restorer)
    SYS_PAUSE,
    SYS_GETPPID,
    SYS_SETPGID,
    SYS_GETPGID,
    SYS_TCSETPGRP,
    SYS_TCGETPGRP,
    SYSCALL_COUNT
} SYSCALL_NR;

#endif
