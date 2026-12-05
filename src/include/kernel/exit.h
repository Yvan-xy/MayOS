#ifndef MAY_EXIT_H
#define MAY_EXIT_H

#include <system.h>
#include <kernel/thread.h>

/* How a process ended, as waitpid reports it (<mayos/wait.h>). */
#define EXIT_NORMAL(code)   (((code) & 0xff) << 8)     // exit(code)
#define EXIT_SIGNALED(sig)  (sig)                      // killed by sig

/* End the current process with that status. Interrupts on. */
void exit_process(int32_t status) __attribute__((noreturn));
void sys_exit(int32_t code) __attribute__((noreturn));

/* Wait for a child: pid > 0 that one, -1 any, 0 one in the caller's
 * group, < -1 one in group -pid. Reaps a child that ended, or (with
 * WUNTRACED) reports one that stopped and hasn't been reported, and
 * returns its pid; with WNOHANG, 0 if there is none yet. -1 if no child
 * matches. */
int32_t sys_waitpid(int32_t pid, int32_t* status, uint32_t options);

#endif
