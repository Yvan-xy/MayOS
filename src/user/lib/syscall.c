/* System call wrappers: number in eax, arguments in ebx, ecx, edx,
 * int $0x80, result in eax. */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <dirent.h>
#include <mayos/syscall.h>

#define _syscall0(NUMBER) ({                                                \
    intptr_t retval;                                                        \
    asm volatile("int $0x80" : "=a"(retval) : "a"(NUMBER) : "memory");      \
    retval;                                                                 \
})

#define _syscall1(NUMBER, ARG1) ({                                          \
    intptr_t retval;                                                        \
    asm volatile("int $0x80" : "=a"(retval)                                 \
                 : "a"(NUMBER), "b"(ARG1) : "memory");                      \
    retval;                                                                 \
})

#define _syscall2(NUMBER, ARG1, ARG2) ({                                    \
    intptr_t retval;                                                        \
    asm volatile("int $0x80" : "=a"(retval)                                 \
                 : "a"(NUMBER), "b"(ARG1), "c"(ARG2) : "memory");           \
    retval;                                                                 \
})

#define _syscall3(NUMBER, ARG1, ARG2, ARG3) ({                              \
    intptr_t retval;                                                        \
    asm volatile("int $0x80" : "=a"(retval)                                 \
                 : "a"(NUMBER), "b"(ARG1), "c"(ARG2), "d"(ARG3) : "memory"); \
    retval;                                                                 \
})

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

void putchar(char ch) {
    _syscall1(SYS_PUTCHAR, ch);
}

void clear(void) {
    _syscall0(SYS_CLEAR);
}
