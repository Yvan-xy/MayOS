#ifndef MAYOS_USER_UNISTD_H
#define MAYOS_USER_UNISTD_H

/* System call wrappers (src/user/lib/syscall.c). */

#include <stdint.h>
#include <stdbool.h>
#include <mayos/fs.h>
#include <mayos/wait.h>

// processes
uint32_t getpid(void);
uint32_t getppid(void);
int32_t fork(void);                     // child's pid to the parent, 0 to the child, -1 on error
/* Wait for a child to end (or stop, with WUNTRACED) and give its pid; the
 * status says how (<mayos/wait.h>). pid: > 0 that child, -1 any, 0 one in
 * the caller's group, < -1 one in group -pid. With WNOHANG, 0 if none is
 * ready. -1 if there's no such child, or a signal handler ran. */
int32_t waitpid(int32_t pid, int32_t* status, uint32_t options);
int32_t wait(int32_t* status);          // waitpid(-1, status, 0)

// process groups, for job control
int32_t setpgid(int32_t pid, int32_t pgid);    // pid (0: me, or a child) into group pgid (0: its pid)
int32_t getpgid(int32_t pid);                  // 0: me
int32_t getpgrp(void);
int32_t tcsetpgrp(int32_t fd, int32_t pgid);   // the console's foreground group (fd open on it)
int32_t tcgetpgrp(int32_t fd);                 // ... 0 if none; -1 if fd isn't the console
int32_t execv(const char* path, const char* argv[]);   // returns only on error
void ps(void);

// time
int32_t msleep(uint32_t ms);            // sleep ms milliseconds: 0, or the ms left if a signal came
uint32_t sleep(uint32_t seconds);       // ... seconds: 0, or the seconds left
uint32_t uptime(void);                  // milliseconds since boot
uint32_t alarm(uint32_t seconds);       // SIGALRM then (0: cancel); the old alarm's seconds left
int32_t pause(void);                    // wait for a signal that runs a handler: -1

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
