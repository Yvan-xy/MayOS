#ifndef MAY_KERNEL_SIGNAL_H
#define MAY_KERNEL_SIGNAL_H

/* Signals (kernel/signal.c).
 *
 * Sending a signal marks it pending in the target and, if the target is
 * blocked in a wait a signal may end (thread_wait), wakes it. Pending
 * signals are acted on when a process is about to return to user mode
 * (signal_deliver, at the end of every syscall, interrupt and exception
 * from user mode): the process is terminated, stopped, or enters its
 * handler on a frame the arch pushes on its user stack. The handler
 * returns into the user library's restorer, which calls sigreturn to put
 * back what was interrupted.
 *
 * A syscall that a signal interrupts while it waits returns ERESTART (or
 * ERESTARTNOHAND). If a handler runs, the program sees -1, unless the
 * handler has SA_RESTART and the syscall allows it; otherwise (the signal
 * stopped the process, or was ignored) the syscall starts over as if
 * nothing happened.
 */

#include <mayos/signal.h>
#include <stdbool.h>
#include <stdint.h>

struct task_struct;
struct regs;

#define ERESTART        (-512)  // restart unless a handler without SA_RESTART runs
#define ERESTARTNOHAND  (-514)  // restart unless any handler runs
/* msleep: restart for the ms left (the task's sleep_left), unless a
 * handler runs: then they are its result. */
#define ERESTARTSLEEP   (-516)

/* A process's action for one signal. */
struct k_sigaction {
    uintptr_t handler;          // SIG_DFL, SIG_IGN or a user function
    uintptr_t restorer;         // where the handler returns to
    sigset_t mask;              // blocked while it runs
    uint32_t flags;             // SA_*
};

#define SIG_BIT(sig)    (1u << (sig))

/* Send sig to t, or to every process in group pgid (false if there is
 * none; sig 0 only checks that). Any context, interrupt handlers
 * included. */
void signal_send(struct task_struct* t, int sig);
bool signal_send_group(int32_t pgid, int sig);

/* t has a signal that ends an interruptible wait: pending and not blocked. */
bool signal_pending(struct task_struct* t);
bool signal_ignored_or_blocked(struct task_struct* t, int sig);

/* Act on the current process's pending signals before it returns to user
 * mode through r: called at the end of every trap from user mode, with
 * interrupts off; returns with them off. syscall: the trap was a syscall,
 * whose result is in r already (and may be ERESTART). */
void signal_deliver(struct regs* r, bool syscall);

/* fork and exec: a child starts with nothing pending; exec resets caught
 * signals to SIG_DFL (ignored ones stay ignored). */
void signal_fork(struct task_struct* child);
void signal_exec(struct task_struct* t);

int32_t sys_kill(int32_t pid, int32_t sig);
int32_t sys_sigaction(int32_t sig, const struct sigaction* act, struct sigaction* old);
int32_t sys_sigprocmask(int32_t how, sigset_t set, sigset_t* old);
intptr_t sys_sigreturn(void);
int32_t sys_pause(void);
int32_t sys_setpgid(int32_t pid, int32_t pgid);
int32_t sys_getpgid(int32_t pid);   // 0: the caller

/* What each arch provides (src/arch/<arch>/signal.c). */

/* Push a signal frame on the user stack: the registers in r, the FP
 * state and blocked, then make r enter handler(sig), returning to
 * restorer. false if the stack has no room. */
bool arch_signal_frame(struct regs* r, int sig, uintptr_t handler, uintptr_t restorer,
                       sigset_t blocked);
/* sigreturn: restore r and the FP state from the frame that
 * arch_signal_frame pushed (the user stack pointer now points at it, or
 * just past the return address it held), and give back its blocked set.
 * Only what user mode may change is taken from the frame. false if the
 * frame isn't readable. */
bool arch_signal_return(struct regs* r, sigset_t* blocked);

/* A syscall's result in r, and making r execute the syscall again (the
 * arch keeps its number and first argument for this; set_arg0 changes
 * the first argument it is restarted with). */
intptr_t arch_syscall_result(struct regs* r);
void arch_syscall_set_result(struct regs* r, intptr_t value);
void arch_syscall_set_arg0(struct regs* r, uintptr_t value);
void arch_syscall_restart(struct regs* r);

#endif
