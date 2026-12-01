/* The syscall boundary.
 *
 * start.s calls syscall_table[eax](ebx, ecx, edx) for int 0x80. Syscalls
 * that take pointers go through a do_* function here first, which checks
 * that the pointers and strings lie in mapped user memory of the calling
 * process (never kernel memory), then calls the sys_* implementation. The
 * kernel itself calls sys_* directly with kernel pointers (exec reading a
 * file, starting /bin/init).
 */
#include <fs/fs.h>
#include <system.h>
#include <lib/exec.h>
#include <dev/console.h>
#include <arch/idt.h>
#include <kernel/fork.h>
#include <kernel/exit.h>
#include <kernel/memory.h>
#include <kernel/thread.h>
#include <kernel/syscall.h>
#include <mayos/syscall.h>

typedef void* syscall;

syscall syscall_table[SYSCALL_COUNT];
const uint32_t syscall_count = SYSCALL_COUNT;   // start.s rejects eax >= this

static bool path_ok(const char* path) {
    return user_str_ok(path, MAX_PATH_LEN);
}

// processes

static uint32_t do_getpid(void) {
    return running_thread()->pid;
}

static int32_t do_execv(const char* path, const char* argv[]) {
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

static int32_t do_wait(int32_t* status) {
    if (status != NULL && !user_range_ok(status, sizeof(*status))) {
        return -1;
    }
    return sys_wait(status);
}

// files

static int32_t do_read(int32_t fd, void* buf, uint32_t count) {
    if (!user_range_ok(buf, count)) {
        return -1;
    }
    return sys_read(fd, buf, count);
}

static int32_t do_write(int32_t fd, const void* buf, uint32_t count) {
    if (!user_range_ok(buf, count)) {
        return -1;
    }
    return sys_write(fd, buf, count);
}

static int32_t do_open(const char* path, uint8_t flags) {
    return path_ok(path) ? sys_open(path, flags) : -1;
}

static int32_t do_unlink(const char* path) {
    return path_ok(path) ? sys_unlink(path) : -1;
}

static int32_t do_stat(const char* path, PSTAT buf) {
    if (!path_ok(path) || !user_range_ok(buf, sizeof(*buf))) {
        return -1;
    }
    return sys_stat(path, buf);
}

// directories

static int32_t do_mkdir(const char* path) {
    return path_ok(path) ? sys_mkdir(path) : -1;
}

static int32_t do_rmdir(const char* path) {
    return path_ok(path) ? sys_rmdir(path) : -1;
}

static int32_t do_chdir(const char* path) {
    return path_ok(path) ? sys_chdir(path) : -1;
}

static char* do_getcwd(char* buf, uint32_t size) {
    return user_range_ok(buf, size) ? sys_getcwd(buf, size) : NULL;
}

static PDIR do_opendir(const char* path) {
    return path_ok(path) ? sys_opendir(path) : NULL;
}

// the PDIR handle is checked by fs.c (it must be one of the caller's)
static int32_t do_readdir(PDIR dir, PDIR_ENTRY out) {
    return user_range_ok(out, sizeof(*out)) ? sys_readdir(dir, out) : -1;
}

// console

/* Syscalls with nothing to return still return 0: whatever was left in eax
 * would otherwise reach user mode. */
static int32_t do_clear(void) {
    console_acquire();
    cls();
    console_release();
    return 0;
}

static int32_t do_putchar(char c) {
    sys_putchar(c);
    return 0;
}

static int32_t do_rewinddir(PDIR dir) {
    sys_rewinddir(dir);
    return 0;
}

static int32_t do_ps(void) {
    sys_ps();
    return 0;
}

void syscall_init(void) {
    idt_install_syscall_gate();

    syscall_table[SYS_GETPID]     = do_getpid;
    syscall_table[SYS_WRITE]      = do_write;
    syscall_table[SYS_BRK]        = sys_brk;        // an address, checked against the heap's bounds
    syscall_table[SYS_FORK]       = sys_fork;
    syscall_table[SYS_READ]       = do_read;
    syscall_table[SYS_PUTCHAR]    = do_putchar;
    syscall_table[SYS_CLEAR]      = do_clear;
    syscall_table[SYS_GETCWD]     = do_getcwd;
    syscall_table[SYS_OPEN]       = do_open;
    syscall_table[SYS_CLOSE]      = sys_close;
    syscall_table[SYS_LSEEK]      = sys_lseek;
    syscall_table[SYS_UNLINK]     = do_unlink;
    syscall_table[SYS_MKDIR]      = do_mkdir;
    syscall_table[SYS_OPENDIR]    = do_opendir;
    syscall_table[SYS_CLOSEDIR]   = sys_closedir;
    syscall_table[SYS_READDIR]    = do_readdir;
    syscall_table[SYS_REWINDDIR]  = do_rewinddir;
    syscall_table[SYS_RMDIR]      = do_rmdir;
    syscall_table[SYS_CHDIR]      = do_chdir;
    syscall_table[SYS_STAT]       = do_stat;
    syscall_table[SYS_PS]         = do_ps;
    syscall_table[SYS_EXECV]      = do_execv;
    syscall_table[SYS_EXIT]       = sys_exit;
    syscall_table[SYS_WAIT]       = do_wait;
}
