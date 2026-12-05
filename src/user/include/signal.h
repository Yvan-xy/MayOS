#ifndef MAYOS_USER_SIGNAL_H
#define MAYOS_USER_SIGNAL_H

/* Signals (src/user/lib/syscall.c); the numbers and struct sigaction are
 * in <mayos/signal.h>. */

#include <stdint.h>
#include <mayos/signal.h>

int32_t kill(int32_t pid, int32_t sig);     // pid > 0 a process, 0 the caller's group, < -1 group -pid
int32_t raise(int32_t sig);                 // to the caller
int32_t sigaction(int32_t sig, const struct sigaction* act, struct sigaction* old);
/* The old handler, or SIG_ERR. Syscalls the signal interrupts start over
 * (SA_RESTART); use sigaction to have them fail instead. */
sighandler_t signal(int32_t sig, sighandler_t handler);
int32_t sigprocmask(int32_t how, const sigset_t* set, sigset_t* old);

const char* strsignal(int32_t sig);     // e.g. "Interrupt" for SIGINT
const char* signame(int32_t sig);       // "INT"; NULL if there's no such signal
int32_t signum(const char* name);       // SIGINT for "INT" or "SIGINT"; -1 if none

static inline int sigemptyset(sigset_t* set) { *set = 0; return 0; }
static inline int sigfillset(sigset_t* set) { *set = ~(sigset_t)1; return 0; }
static inline int sigaddset(sigset_t* set, int sig) { *set |= 1u << sig; return 0; }
static inline int sigdelset(sigset_t* set, int sig) { *set &= ~(1u << sig); return 0; }
static inline int sigismember(const sigset_t* set, int sig) { return (*set >> sig) & 1; }

#endif
