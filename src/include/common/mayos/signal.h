#ifndef MAYOS_SIGNAL_H
#define MAYOS_SIGNAL_H

/* Signals, shared by the kernel and user programs. The numbers are
 * Linux's. What each does by default (SIG_DFL):
 *   terminate the process   most of them
 *   stop it                 SIGSTOP, SIGTSTP, SIGTTIN, SIGTTOU
 *   nothing                 SIGCHLD, SIGCONT (which continues a stopped process
 *                           whatever its action)
 * SIGKILL and SIGSTOP can't be caught, ignored or blocked. init (pid 1)
 * only gets the signals it has a handler for. */

#include <stdint.h>

#define SIGHUP      1
#define SIGINT      2       // Ctrl-C
#define SIGQUIT     3       // Ctrl-backslash
#define SIGILL      4       // an illegal instruction
#define SIGTRAP     5       // a breakpoint
#define SIGABRT     6
#define SIGBUS      7       // a misaligned access
#define SIGFPE      8       // an arithmetic fault, e.g. dividing by zero
#define SIGKILL     9
#define SIGUSR1     10
#define SIGSEGV     11      // a bad memory access
#define SIGUSR2     12
#define SIGPIPE     13      // writing to a pipe nobody reads
#define SIGALRM     14      // alarm()
#define SIGTERM     15      // kill's default
#define SIGCHLD     17      // a child exited or stopped
#define SIGCONT     18
#define SIGSTOP     19
#define SIGTSTP     20      // Ctrl-Z
#define SIGTTIN     21      // a background process read the console
#define SIGTTOU     22
#define NSIG        32      // signals are 1 .. NSIG - 1

typedef uint32_t sigset_t;  // bit n is signal n

typedef void (*sighandler_t)(int);
#define SIG_DFL     ((sighandler_t)0)
#define SIG_IGN     ((sighandler_t)1)
#define SIG_ERR     ((sighandler_t)-1)

/* sa_flags */
#define SA_RESTART      0x10000000  // a syscall the signal interrupts starts over
#define SA_NODEFER      0x40000000  // don't block the signal in its own handler
#define SA_RESETHAND    0x80000000  // back to SIG_DFL once caught

struct sigaction {
    sighandler_t sa_handler;
    sigset_t sa_mask;           // blocked while the handler runs, besides the signal
    uint32_t sa_flags;
    void (*sa_restorer)(void);  // where the handler returns to: the user library
                                // sets it to code that calls sigreturn
};

/* sigprocmask's how */
#define SIG_BLOCK       0
#define SIG_UNBLOCK     1
#define SIG_SETMASK     2

#endif
