/* Signals: see kernel/signal.h. One CPU: with interrupts off, nothing else
 * runs, so a check and what follows it can't be split. */
#include <system.h>
#include <lib/debug.h>
#include <lib/printk.h>
#include <kernel/exit.h>
#include <kernel/signal.h>
#include <kernel/thread.h>
#include <kernel/memory.h>
#include <kernel/interrupt.h>

#define UNBLOCKABLE     (SIG_BIT(SIGKILL) | SIG_BIT(SIGSTOP))
#define STOP_SIGNALS    (SIG_BIT(SIGSTOP) | SIG_BIT(SIGTSTP) | SIG_BIT(SIGTTIN) | SIG_BIT(SIGTTOU))
#define DEFAULT_IGNORED (SIG_BIT(SIGCHLD) | SIG_BIT(SIGCONT))
#define ALL_SIGNALS     (~(sigset_t)1)      // there is no signal 0

static bool sig_valid(int32_t sig) {
    return sig > 0 && sig < NSIG;
}

/* Would sig, arriving now, do nothing to t? */
static bool sig_ignored(struct task_struct* t, int sig) {
    uintptr_t handler = t->sig_action[sig].handler;
    if (handler == (uintptr_t)SIG_IGN) {
        return true;
    }
    if (handler == (uintptr_t)SIG_DFL) {
        return t->pid == INIT_PID || (SIG_BIT(sig) & DEFAULT_IGNORED);
    }
    return false;
}

bool signal_ignored_or_blocked(struct task_struct* t, int sig) {
    return sig_ignored(t, sig) || (t->sig_blocked & SIG_BIT(sig));
}

bool signal_pending(struct task_struct* t) {
    return (t->sig_pending & ~t->sig_blocked) != 0;
}

void signal_send(struct task_struct* t, int sig) {
    ASSERT(sig_valid(sig));
    INTR_STATUS old = close_intr();
    if (t->pgdir == NULL || t->status == TASK_HANGING || t->status == TASK_DIED) {
        set_intr_status(old);       // kernel threads have no signals; the dead don't care
        return;
    }
    if (sig == SIGCONT || (sig == SIGKILL && t->pid != INIT_PID)) {
        t->sig_pending &= ~STOP_SIGNALS;
        if (t->status == TASK_STOPPED) {
            thread_unblock(t);      // it carries on in signal_deliver
        }
    } else if (SIG_BIT(sig) & STOP_SIGNALS) {
        t->sig_pending &= ~SIG_BIT(SIGCONT);
    }
    /* An ignored signal is dropped, unless blocked: the action may change
     * before it is unblocked. */
    if (!sig_ignored(t, sig) || (t->sig_blocked & SIG_BIT(sig))) {
        t->sig_pending |= SIG_BIT(sig);
        if (t->interruptible && !(t->sig_blocked & SIG_BIT(sig))) {
            if (t->wait_queue != NULL) {
                list_remove(&t->general_tag);
            }
            thread_unblock(t);      // its wait returns ERESTART
        }
    }
    set_intr_status(old);
}

struct group_signal {
    int32_t pgid;
    int sig;
    bool found;
};

static bool send_if_in_group(list_elem* elem, intptr_t arg) {
    struct group_signal* gs = (struct group_signal*)arg;
    struct task_struct* t = elem2entry(struct task_struct, all_list_tag, elem);
    if (t->pgid == gs->pgid && t->pgdir != NULL) {
        gs->found = true;
        if (gs->sig != 0) {
            signal_send(t, gs->sig);
        }
    }
    return false;
}

bool signal_send_group(int32_t pgid, int sig) {
    struct group_signal gs = {pgid, sig, false};
    INTR_STATUS old = close_intr();
    list_traversal(&thread_all_list, send_if_in_group, (intptr_t)&gs);
    set_intr_status(old);
    return gs.found;
}

void signal_fork(struct task_struct* child) {
    child->sig_pending = 0;
    child->stop_sig = 0;
    child->stop_reported = false;
    child->alarm_set = false;
    child->sleeping = false;
    child->interruptible = false;
    child->wait_queue = NULL;
}

void signal_exec(struct task_struct* t) {
    int sig;
    for (sig = 1; sig < NSIG; sig++) {
        struct k_sigaction* ka = &t->sig_action[sig];
        if (ka->handler != (uintptr_t)SIG_IGN) {
            memset(ka, 0, sizeof(*ka));     // SIG_DFL: the handler is gone with the program
        }
    }
}

// the signal to act on next: SIGKILL first, then the lowest number
static int next_signal(struct task_struct* t) {
    sigset_t ready = t->sig_pending & ~t->sig_blocked;
    if (ready == 0) {
        return 0;
    }
    if (ready & SIG_BIT(SIGKILL)) {
        return SIGKILL;
    }
    return __builtin_ctz(ready);
}

/* Stop cur until SIGCONT or SIGKILL; its parent may learn of it with
 * waitpid(WUNTRACED). Interrupts off. */
static void do_stop(struct task_struct* cur, int sig) {
    cur->stop_sig = sig;
    cur->stop_reported = false;
    struct task_struct* parent = pid2thread(cur->parent_pid);
    if (parent != NULL) {
        signal_send(parent, SIGCHLD);
        if (parent->status == TASK_WAITING) {
            thread_unblock(parent);
        }
    }
    cur->status = TASK_STOPPED;
    schedule();
}

void signal_deliver(struct regs* r, bool syscall) {
    ASSERT(get_intr_status() == INTR_OFF);
    struct task_struct* cur = running_thread();
    intptr_t result = syscall ? arch_syscall_result(r) : 0;
    bool restart = syscall
                   && (result == ERESTART || result == ERESTARTNOHAND || result == ERESTARTSLEEP);
    int sig;
    while ((sig = next_signal(cur)) != 0) {
        cur->sig_pending &= ~SIG_BIT(sig);
        if (sig_ignored(cur, sig)) {
            continue;
        }
        struct k_sigaction* ka = &cur->sig_action[sig];
        if (ka->handler == (uintptr_t)SIG_DFL) {
            if (SIG_BIT(sig) & STOP_SIGNALS) {
                do_stop(cur, sig);
                continue;       // continued: there may be more
            }
            open_intr();
            exit_process(EXIT_SIGNALED(sig));
        }

        /* Into the handler. A syscall it interrupted returns -1 to the
         * program, or starts over once the handler returns. */
        if (restart) {
            if (result == ERESTART && (ka->flags & SA_RESTART)) {
                arch_syscall_restart(r);
            } else {
                arch_syscall_set_result(r, result == ERESTARTSLEEP ? (intptr_t)cur->sleep_left : -1);
            }
            restart = false;
        }
        uintptr_t handler = ka->handler, restorer = ka->restorer;
        sigset_t blocked = cur->sig_blocked;
        cur->sig_blocked |= ka->mask | (ka->flags & SA_NODEFER ? 0 : SIG_BIT(sig));
        cur->sig_blocked &= ~UNBLOCKABLE;
        if (ka->flags & SA_RESETHAND) {
            memset(ka, 0, sizeof(*ka));
        }
        open_intr();    // writing the user stack may fault pages in
        bool pushed = arch_signal_frame(r, sig, handler, restorer, blocked);
        if (!pushed) {
            printk("\n[kernel] %s (pid %d) killed: no stack for a signal handler\n",
                   cur->name, cur->pid);
            exit_process(EXIT_SIGNALED(SIGSEGV));
        }
        close_intr();
        break;      // signals still pending come when the handler returns
    }
    if (restart) {      // nothing ran in between: carry on waiting
        if (result == ERESTARTSLEEP) {
            arch_syscall_set_arg0(r, cur->sleep_left);
        }
        arch_syscall_restart(r);
    }
}

int32_t sys_kill(int32_t pid, int32_t sig) {
    if (sig != 0 && !sig_valid(sig)) {
        return -1;
    }
    struct task_struct* cur = running_thread();
    if (pid > 0) {
        INTR_STATUS old = close_intr();
        struct task_struct* t = pid2thread(pid);
        bool ok = t != NULL && t->pgdir != NULL;
        if (ok && sig != 0) {
            signal_send(t, sig);
        }
        set_intr_status(old);
        return ok ? 0 : -1;
    }
    if (pid == -1) {
        return -1;      // every process: not supported
    }
    return signal_send_group(pid == 0 ? cur->pgid : -pid, sig) ? 0 : -1;
}

int32_t sys_sigaction(int32_t sig, const struct sigaction* act, struct sigaction* old) {
    struct task_struct* cur = running_thread();
    if (!sig_valid(sig) || (act != NULL && (sig == SIGKILL || sig == SIGSTOP))) {
        return -1;
    }
    struct k_sigaction* ka = &cur->sig_action[sig];
    struct k_sigaction new = {0};
    if (act != NULL) {      // read before old is written: they may be the same
        new.handler = (uintptr_t)act->sa_handler;
        new.restorer = (uintptr_t)act->sa_restorer;
        new.mask = act->sa_mask & ALL_SIGNALS & ~UNBLOCKABLE;
        new.flags = act->sa_flags & (SA_RESTART | SA_NODEFER | SA_RESETHAND);
    }
    INTR_STATUS old_status = close_intr();
    if (old != NULL) {
        old->sa_handler = (sighandler_t)ka->handler;
        old->sa_mask = ka->mask;
        old->sa_flags = ka->flags;
        old->sa_restorer = (void (*)(void))ka->restorer;
    }
    if (act != NULL) {
        *ka = new;
        if (sig_ignored(cur, sig)) {
            cur->sig_pending &= ~SIG_BIT(sig);      // a pending one is dropped too
        }
    }
    set_intr_status(old_status);
    return 0;
}

int32_t sys_sigprocmask(int32_t how, sigset_t set, sigset_t* old) {
    struct task_struct* cur = running_thread();
    if (how != SIG_BLOCK && how != SIG_UNBLOCK && how != SIG_SETMASK) {
        return -1;
    }
    if (old != NULL) {
        *old = cur->sig_blocked;
    }
    switch (how) {
    case SIG_BLOCK:
        cur->sig_blocked |= set;
        break;
    case SIG_UNBLOCK:
        cur->sig_blocked &= ~set;
        break;
    case SIG_SETMASK:
        cur->sig_blocked = set;
        break;
    default:
        return -1;
    }
    cur->sig_blocked &= ALL_SIGNALS & ~UNBLOCKABLE;
    return 0;   // what is now unblocked is delivered on the way out
}

/* Back from a handler: restore what it interrupted. The result is what
 * the arch's syscall path stores as this syscall's result: the restored
 * register, so it stays as it was. */
intptr_t sys_sigreturn(void) {
    struct task_struct* cur = running_thread();
    struct regs* r = arch_user_regs(cur);
    sigset_t blocked;
    if (!arch_signal_return(r, &blocked)) {
        printk("\n[kernel] %s (pid %d) killed: bad signal frame\n", cur->name, cur->pid);
        exit_process(EXIT_SIGNALED(SIGSEGV));
    }
    cur->sig_blocked = blocked & ALL_SIGNALS & ~UNBLOCKABLE;
    return arch_syscall_result(r);
}

/* setpgid: move process pid (0: the caller), which is the caller or its
 * child, into group pgid (0: pid's own number), which must be a new group
 * of its own or one that exists. */
int32_t sys_setpgid(int32_t pid, int32_t pgid) {
    struct task_struct* cur = running_thread();
    if (pid == 0) {
        pid = cur->pid;
    }
    if (pgid == 0) {
        pgid = pid;
    }
    if (pid < 0 || pgid < 0) {
        return -1;
    }
    INTR_STATUS old = close_intr();
    struct task_struct* t = pid2thread(pid);
    bool ok = t != NULL && t->pgdir != NULL && t->status != TASK_HANGING
              && (t == cur || t->parent_pid == cur->pid)
              && (pgid == pid || signal_send_group(pgid, 0));
    if (ok) {
        t->pgid = pgid;
    }
    set_intr_status(old);
    return ok ? 0 : -1;
}

int32_t sys_getpgid(int32_t pid) {
    INTR_STATUS old = close_intr();
    struct task_struct* t = pid == 0 ? running_thread() : pid2thread(pid);
    int32_t pgid = t != NULL && t->pgdir != NULL ? t->pgid : -1;
    set_intr_status(old);
    return pgid;
}

/* Wait for a signal that runs a handler (or ends the process). */
int32_t sys_pause(void) {
    INTR_STATUS old = close_intr();
    while (thread_wait(NULL, TASK_BLOCKED)) {
        // woken with nothing pending: e.g. SIGCONT took back a stop signal
    }
    set_intr_status(old);
    return ERESTARTNOHAND;
}
