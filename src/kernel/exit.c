#include <fs/fs.h>
#include <lib/debug.h>
#include <mayos/wait.h>
#include <kernel/exit.h>
#include <kernel/memory.h>
#include <kernel/interrupt.h>


/* Free user's resource: memory (the top-level page table goes when the
 * parent reaps it, see thread_exit), opened files and directories. */
static void release_prog_resource(struct task_struct* release_thread) {
    user_pages_release(release_thread);
    close_dir_handles(release_thread->pid);

    /* Close the opened files, stdin, stdout and stderr too. */
    uint8_t fd_idx = 0;
    while (fd_idx < MAX_FILES_OPEN_PER_PROC) {
        if (release_thread->fd_table[fd_idx] != -1) {
            sys_close(fd_idx);
        }
        fd_idx++;
    }
}

/* Hand the exiting process's children to init. A stopped one would never
 * be continued: like an orphaned stopped process group on Unix, it gets
 * SIGHUP and SIGCONT. */
static bool init_adopt_a_child(list_elem* pelem, intptr_t pid) {
    struct task_struct* pthread =
        elem2entry(struct task_struct, all_list_tag, pelem);
    if (pthread->parent_pid == pid) {
        pthread->parent_pid = INIT_PID;
        if (pthread->status == TASK_STOPPED) {
            signal_send(pthread, SIGHUP);
            signal_send(pthread, SIGCONT);
        }
    }
    return false;
}

struct wait_query {
    pid_t parent;
    int32_t pid;            // waitpid's
    int32_t pgid;           // the group it means, if pid is 0 or < -1
    bool untraced;
    bool any;               // out: some child matches
    struct task_struct* ready;      // out: one to report
};

static bool wait_check(list_elem* pelem, intptr_t arg) {
    struct wait_query* q = (struct wait_query*)arg;
    struct task_struct* t = elem2entry(struct task_struct, all_list_tag, pelem);
    if (t->parent_pid != q->parent
            || (q->pid > 0 && t->pid != q->pid)
            || ((q->pid == 0 || q->pid < -1) && t->pgid != q->pgid)) {
        return false;
    }
    q->any = true;
    if (t->status == TASK_HANGING
            || (q->untraced && t->status == TASK_STOPPED && !t->stop_reported)) {
        q->ready = t;
        return true;
    }
    return false;
}

/* Interrupts stay off from the check to the block: otherwise a child
 * could exit in between, see that we aren't waiting yet, and never wake
 * us. */
int32_t sys_waitpid(int32_t pid, int32_t* status, uint32_t options) {
    if (options & ~(WNOHANG | WUNTRACED)) {
        return -1;
    }
    struct task_struct* cur = running_thread();
    struct wait_query q = {cur->pid, pid, pid == 0 ? cur->pgid : -pid, options & WUNTRACED};
    INTR_STATUS old_status = close_intr();
    bool interrupted = false;
    while (1) {
        q.any = false;
        q.ready = NULL;
        list_traversal(&thread_all_list, wait_check, (intptr_t)&q);
        if (q.ready != NULL) {
            struct task_struct* child = q.ready;
            pid_t child_pid = child->pid;
            if (child->status == TASK_STOPPED) {
                child->stop_reported = true;
                if (status != NULL) {
                    *status = (child->stop_sig << 8) | 0x7f;
                }
            } else {
                if (status != NULL) {
                    *status = child->exit_status;
                }
                thread_exit(child, false);      // its PCB and pid go
            }
            set_intr_status(old_status);
            return child_pid;
        }
        if (!q.any || (options & WNOHANG)) {
            set_intr_status(old_status);
            return q.any ? 0 : -1;
        }
        if (interrupted) {
            set_intr_status(old_status);
            return ERESTART;
        }
        /* The child wakes us when it exits or stops; a signal may too,
         * and then we look once more: SIGCHLD comes just before the child
         * that sent it wakes us. */
        interrupted = !thread_wait(NULL, TASK_WAITING);
    }
}

static void wake_if_waiting(struct task_struct* pthread) {
    if (pthread != NULL && pthread->status == TASK_WAITING) {
        thread_unblock(pthread);
    }
}

void exit_process(int32_t status) {
    struct task_struct* child_thread = running_thread();
    child_thread->exit_status = status;
    if (child_thread->pid == INIT_PID) {
        PANIC("exit_process: init exited");
    }

    /* Release all resource. */
    release_prog_resource(child_thread);

    /* From here until we stop running, a parent must not see us half-way:
     * waking it and becoming HANGING happen together. */
    close_intr();
    child_thread->alarm_set = false;

    /* Adopt all child process to init process, and let init reap the ones
     * that have already exited. */
    list_traversal(&thread_all_list, init_adopt_a_child, child_thread->pid);
    wake_if_waiting(pid2thread(INIT_PID));

    /* Tell the parent, and wake it if it is waiting. */
    struct task_struct* parent = pid2thread(child_thread->parent_pid);
    if (parent != NULL) {
        signal_send(parent, SIGCHLD);
        wake_if_waiting(parent);
    }

    thread_block(TASK_HANGING);
    PANIC("exit_process: a dead process was scheduled");
}

void sys_exit(int32_t code) {
    exit_process(EXIT_NORMAL(code));
}
