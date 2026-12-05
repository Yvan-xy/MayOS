/* System call wrappers, on top of the arch's __syscall3 (syscall_arch.h). */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <dirent.h>
#include <syscall_arch.h>
#include <mayos/syscall.h>

#define _syscall0(NR)               __syscall3(NR, 0, 0, 0)
#define _syscall1(NR, A)            __syscall3(NR, (intptr_t)(A), 0, 0)
#define _syscall2(NR, A, B)         __syscall3(NR, (intptr_t)(A), (intptr_t)(B), 0)
#define _syscall3(NR, A, B, C)      __syscall3(NR, (intptr_t)(A), (intptr_t)(B), (intptr_t)(C))

// processes

uint32_t getpid(void) {
    return _syscall0(SYS_GETPID);
}

int32_t fork(void) {
    return _syscall0(SYS_FORK);
}

int32_t wait(int32_t* status) {
    return _syscall1(SYS_WAIT, status);
}

int32_t execv(const char* path, const char* argv[]) {
    return _syscall2(SYS_EXECV, path, argv);
}

void exit(int32_t status) {
    _syscall1(SYS_EXIT, status);
    while (1);  // not reached
}

void ps(void) {
    _syscall0(SYS_PS);
}

// time

int32_t msleep(uint32_t ms) {
    return _syscall1(SYS_MSLEEP, ms);
}

uint32_t sleep(uint32_t seconds) {
    if (seconds > 1000 * 1000) {    // the kernel's limit, and no overflow below
        seconds = 1000 * 1000;
    }
    return (msleep(seconds * 1000) + 999) / 1000;    // the seconds left, rounded up
}

uint32_t uptime(void) {
    return _syscall0(SYS_UPTIME);
}

// memory: the heap is [start, break); malloc (malloc.c) grows it with sbrk

int32_t brk(void* addr) {
    return (void*)_syscall1(SYS_BRK, addr) == addr ? 0 : -1;
}

void* sbrk(intptr_t increment) {
    uintptr_t cur = _syscall1(SYS_BRK, 0);
    if (increment == 0) {
        return (void*)cur;
    }
    uintptr_t want = cur + increment;
    if ((uintptr_t)_syscall1(SYS_BRK, want) != want) {
        return (void*)-1;
    }
    return (void*)cur;
}

// files

int32_t open(const char* pathname, uint8_t flags) {
    return _syscall2(SYS_OPEN, pathname, flags);
}

int32_t close(int32_t fd) {
    return _syscall1(SYS_CLOSE, fd);
}

int32_t read(int32_t fd, void* buf, uint32_t count) {
    return _syscall3(SYS_READ, fd, buf, count);
}

int32_t write(int32_t fd, const void* buf, uint32_t count) {
    return _syscall3(SYS_WRITE, fd, buf, count);
}

int32_t lseek(int32_t fd, int32_t offset, uint8_t whence) {
    return _syscall3(SYS_LSEEK, fd, offset, whence);
}

int32_t unlink(const char* pathname) {
    return _syscall1(SYS_UNLINK, pathname);
}

int32_t stat(const char* path, PSTAT buf) {
    return _syscall2(SYS_STAT, path, buf);
}

int32_t pipe(int32_t fds[2]) {
    return _syscall1(SYS_PIPE, fds);
}

int32_t dup2(int32_t oldfd, int32_t newfd) {
    return _syscall2(SYS_DUP2, oldfd, newfd);
}

// directories

int32_t mkdir(const char* pathname) {
    return _syscall1(SYS_MKDIR, pathname);
}

int32_t rmdir(const char* pathname) {
    return _syscall1(SYS_RMDIR, pathname);
}

int32_t chdir(const char* path) {
    return _syscall1(SYS_CHDIR, path);
}

char* getcwd(char* buf, uint32_t size) {
    return (char*)_syscall2(SYS_GETCWD, buf, size);
}

PDIR opendir(const char* name) {
    return (PDIR)_syscall1(SYS_OPENDIR, name);
}

int32_t closedir(PDIR dir) {
    return _syscall1(SYS_CLOSEDIR, dir);
}

// like the C library's, the entry is overwritten by the next call
PDIR_ENTRY readdir(PDIR dir) {
    static DIR_ENTRY entry;
    return _syscall2(SYS_READDIR, dir, &entry) == 0 ? &entry : NULL;
}

void rewinddir(PDIR dir) {
    _syscall1(SYS_REWINDDIR, dir);
}

// console

// through fd 1 like printf, so it follows the shell's | and >
void putchar(char ch) {
    write(FD_STDOUT, &ch, 1);
}

void clear(void) {
    _syscall0(SYS_CLEAR);
}
