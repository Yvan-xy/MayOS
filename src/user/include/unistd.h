#ifndef MAYOS_USER_UNISTD_H
#define MAYOS_USER_UNISTD_H

/* System call wrappers (src/user/lib/syscall.c). */

#include <stdint.h>
#include <stdbool.h>
#include <mayos/fs.h>

// processes
uint32_t getpid(void);
int32_t fork(void);                     // child's pid to the parent, 0 to the child, -1 on error
int32_t wait(int32_t* status);          // reap any child, -1 if there are none
int32_t execv(const char* path, const char* argv[]);   // returns only on error
void ps(void);

// time
int32_t msleep(uint32_t ms);            // sleep ms milliseconds: 0
uint32_t sleep(uint32_t seconds);       // ... seconds: 0
uint32_t uptime(void);                  // milliseconds since boot

// files
int32_t open(const char* pathname, uint8_t flags);
int32_t close(int32_t fd);
int32_t read(int32_t fd, void* buf, uint32_t count);   // 0 at end of file (or Ctrl-D), -1 on error
int32_t write(int32_t fd, const void* buf, uint32_t count);
int32_t lseek(int32_t fd, int32_t offset, uint8_t whence);
int32_t unlink(const char* pathname);
int32_t stat(const char* path, PSTAT buf);
int32_t pipe(int32_t fds[2]);           // fds[0] reads what fds[1] writes; 0 or -1
int32_t dup2(int32_t oldfd, int32_t newfd);    // newfd now means oldfd's file; newfd or -1

// directories
int32_t mkdir(const char* pathname);
int32_t rmdir(const char* pathname);
int32_t chdir(const char* path);
char* getcwd(char* buf, uint32_t size);

// memory: move the end of the heap ("break"); malloc uses these
int32_t brk(void* addr);                // 0, or -1 if the heap can't end at addr
void* sbrk(intptr_t increment);         // the old break, or (void*)-1

// console
void clear(void);

#endif
