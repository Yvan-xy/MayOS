/* The syscall boundary.
 *
 * The arch's syscall entry calls syscall_dispatch(nr, a0, a1, a2) with the
 * registers the program put the number and arguments in, stores the result
 * and calls signal_deliver before going back to user mode. Every syscall
 * takes three register-sized arguments, whatever it uses. Syscalls that
 * take pointers check that the pointers and strings lie in mapped user
 * memory of the calling process (never kernel memory), and that memory the
 * kernel writes is no longer shared copy-on-write, then call the sys_*
 * implementation. The kernel itself calls sys_* directly with kernel
 * pointers (exec reading a file, starting /bin/init).
 */
#include <fs/fs.h>
#include <system.h>
#include <lib/exec.h>
#include <dev/console.h>
#include <kernel/fork.h>
#include <kernel/exit.h>
#include <kernel/timer.h>
#include <kernel/memory.h>
#include <kernel/thread.h>
#include <kernel/syscall.h>
#include <mayos/syscall.h>

#define ARGS uintptr_t a0 UNUSED, uintptr_t a1 UNUSED, uintptr_t a2 UNUSED

static bool path_ok(const char* path) {
    return user_str_ok(path, MAX_PATH_LEN);
}

// processes

static intptr_t do_getpid(ARGS) {
    return running_thread()->pid;
}

static intptr_t do_fork(ARGS) {
    return sys_fork();
}

static intptr_t do_execv(ARGS) {
    const char* path = (const char*)a0;
    const char** argv = (const char**)a1;
    uint32_t i;
    if (!path_ok(path)) {
        return -1;
    }
    for (i = 0; ; i++) {
        if (i > MAX_EXEC_ARGS || !user_range_ok(&argv[i], sizeof(argv[i]))) {
            return -1;
        }
        if (argv[i] == NULL) {
            break;
        }
        if (!user_str_ok(argv[i], MAX_ARG_BYTES)) {
            return -1;
        }
    }
    return sys_execv(path, argv);
}

static intptr_t do_getppid(ARGS) {
    return running_thread()->parent_pid;
}

static intptr_t do_exit(ARGS) {
    sys_exit((int32_t)a0);
}

static intptr_t do_waitpid(ARGS) {
    int32_t* status = (int32_t*)a1;
    if (status != NULL && !user_range_writable(status, sizeof(*status))) {
        return -1;
    }
    return sys_waitpid((int32_t)a0, status, a2);
}

// signals

static intptr_t do_kill(ARGS) {
    return sys_kill((int32_t)a0, (int32_t)a1);
}

static intptr_t do_sigaction(ARGS) {
    const struct sigaction* act = (const struct sigaction*)a1;
    struct sigaction* old = (struct sigaction*)a2;
    if ((act != NULL && !user_range_ok(act, sizeof(*act)))
            || (old != NULL && !user_range_writable(old, sizeof(*old)))) {
        return -1;
    }
    return sys_sigaction((int32_t)a0, act, old);
}

static intptr_t do_sigprocmask(ARGS) {
    sigset_t* old = (sigset_t*)a2;
    if (old != NULL && !user_range_writable(old, sizeof(*old))) {
        return -1;
    }
    return sys_sigprocmask((int32_t)a0, (sigset_t)a1, old);
}

static intptr_t do_sigreturn(ARGS) {
    return sys_sigreturn();
}

static intptr_t do_pause(ARGS) {
    return sys_pause();
}

// process groups and the console's foreground group

static intptr_t do_setpgid(ARGS) {
    return sys_setpgid((int32_t)a0, (int32_t)a1);
}

static intptr_t do_getpgid(ARGS) {
    return sys_getpgid((int32_t)a0);
}

static intptr_t do_tcsetpgrp(ARGS) {
    return sys_tcsetpgrp((int32_t)a0, (int32_t)a1);
}

static intptr_t do_tcgetpgrp(ARGS) {
    return sys_tcgetpgrp((int32_t)a0);
}

static intptr_t do_brk(ARGS) {
    return sys_brk(a0);    // an address, checked against the heap's bounds
}

static intptr_t do_ps(ARGS) {
    sys_ps();
    return 0;
}

// time

static intptr_t do_msleep(ARGS) {
    return sys_msleep(a0);
}

static intptr_t do_uptime(ARGS) {
    return sys_uptime();
}

static intptr_t do_alarm(ARGS) {
    return sys_alarm(a0);
}

// files

static intptr_t do_read(ARGS) {
    void* buf = (void*)a1;
    if (!user_range_writable(buf, a2)) {
        return -1;
    }
    return sys_read((int32_t)a0, buf, a2);
}

static intptr_t do_write(ARGS) {
    const void* buf = (const void*)a1;
    if (!user_range_ok(buf, a2)) {
        return -1;
    }
    return sys_write((int32_t)a0, buf, a2);
}

static intptr_t do_open(ARGS) {
    const char* path = (const char*)a0;
    return path_ok(path) ? sys_open(path, (uint8_t)a1) : -1;
}

static intptr_t do_close(ARGS) {
    return sys_close((int32_t)a0);
}

static intptr_t do_dup2(ARGS) {
    return sys_dup2((int32_t)a0, (int32_t)a1);
}

static intptr_t do_pipe(ARGS) {
    int32_t* user_fds = (int32_t*)a0;
    int32_t fds[2];
    if (!user_range_writable(user_fds, sizeof(fds)) || sys_pipe(fds) == -1) {
        return -1;
    }
    user_fds[0] = fds[0];
    user_fds[1] = fds[1];
    return 0;
}

static intptr_t do_lseek(ARGS) {
    return sys_lseek((int32_t)a0, (int32_t)a1, (uint8_t)a2);
}

static intptr_t do_unlink(ARGS) {
    const char* path = (const char*)a0;
    return path_ok(path) ? sys_unlink(path) : -1;
}

static intptr_t do_stat(ARGS) {
    const char* path = (const char*)a0;
    PSTAT buf = (PSTAT)a1;
    if (!path_ok(path) || !user_range_writable(buf, sizeof(*buf))) {
        return -1;
    }
    return sys_stat(path, buf);
}

// directories

static intptr_t do_mkdir(ARGS) {
    const char* path = (const char*)a0;
    return path_ok(path) ? sys_mkdir(path) : -1;
}

static intptr_t do_rmdir(ARGS) {
    const char* path = (const char*)a0;
    return path_ok(path) ? sys_rmdir(path) : -1;
}

static intptr_t do_chdir(ARGS) {
    const char* path = (const char*)a0;
    return path_ok(path) ? sys_chdir(path) : -1;
}

static intptr_t do_getcwd(ARGS) {
    char* buf = (char*)a0;
    return user_range_writable(buf, a1) ? (intptr_t)sys_getcwd(buf, a1) : 0;
}

/* Directory handles are kernel pointers, opaque to the program; fs.c checks
 * that the ones it gets back are the caller's. */
static intptr_t do_opendir(ARGS) {
    const char* path = (const char*)a0;
    return path_ok(path) ? (intptr_t)sys_opendir(path) : 0;
}

static intptr_t do_closedir(ARGS) {
    return sys_closedir((PDIR)a0);
}

static intptr_t do_readdir(ARGS) {
    PDIR_ENTRY out = (PDIR_ENTRY)a1;
    return user_range_writable(out, sizeof(*out)) ? sys_readdir((PDIR)a0, out) : -1;
}

static intptr_t do_rewinddir(ARGS) {
    sys_rewinddir((PDIR)a0);
    return 0;
}

// console

static intptr_t do_clear(ARGS) {
    console_acquire();
    cls();
    console_release();
    return 0;
}

static intptr_t do_putchar(ARGS) {
    sys_putchar((char)a0);
    return 0;
}

typedef intptr_t syscall_fn(uintptr_t a0, uintptr_t a1, uintptr_t a2);

static syscall_fn* const syscall_table[SYSCALL_COUNT] = {
    [SYS_GETPID]    = do_getpid,
    [SYS_WRITE]     = do_write,
    [SYS_BRK]       = do_brk,
    [SYS_FORK]      = do_fork,
    [SYS_READ]      = do_read,
    [SYS_PUTCHAR]   = do_putchar,
    [SYS_CLEAR]     = do_clear,
    [SYS_GETCWD]    = do_getcwd,
    [SYS_OPEN]      = do_open,
    [SYS_CLOSE]     = do_close,
    [SYS_LSEEK]     = do_lseek,
    [SYS_UNLINK]    = do_unlink,
    [SYS_MKDIR]     = do_mkdir,
    [SYS_OPENDIR]   = do_opendir,
    [SYS_CLOSEDIR]  = do_closedir,
    [SYS_READDIR]   = do_readdir,
    [SYS_REWINDDIR] = do_rewinddir,
    [SYS_RMDIR]     = do_rmdir,
    [SYS_CHDIR]     = do_chdir,
    [SYS_STAT]      = do_stat,
    [SYS_PS]        = do_ps,
    [SYS_EXECV]     = do_execv,
    [SYS_EXIT]      = do_exit,
    [SYS_WAITPID]   = do_waitpid,
    [SYS_PIPE]      = do_pipe,
    [SYS_DUP2]      = do_dup2,
    [SYS_MSLEEP]    = do_msleep,
    [SYS_UPTIME]    = do_uptime,
    [SYS_ALARM]     = do_alarm,
    [SYS_KILL]      = do_kill,
    [SYS_SIGACTION] = do_sigaction,
    [SYS_SIGPROCMASK] = do_sigprocmask,
    [SYS_SIGRETURN] = do_sigreturn,
    [SYS_PAUSE]     = do_pause,
    [SYS_GETPPID]   = do_getppid,
    [SYS_SETPGID]   = do_setpgid,
    [SYS_GETPGID]   = do_getpgid,
    [SYS_TCSETPGRP] = do_tcsetpgrp,
    [SYS_TCGETPGRP] = do_tcgetpgrp,
};

/* The result goes back in the register the arch returns values in; an
 * unknown number fails with -1. */
intptr_t syscall_dispatch(uintptr_t nr, uintptr_t a0, uintptr_t a1, uintptr_t a2) {
    if (nr >= SYSCALL_COUNT || syscall_table[nr] == NULL) {
        return -1;
    }
    return syscall_table[nr](a0, a1, a2);
}
