#include <fs/fs.h>
#include <lib/debug.h>
#include <kernel/exit.h>
#include <kernel/memory.h>
#include <kernel/interrupt.h>

#define INIT_PID 1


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

/* list_traversal's callback function. */
static bool find_child(list_elem* pelem, intptr_t ppid) {
    struct task_struct* pthread =
        elem2entry(struct task_struct, all_list_tag, pelem);
    if (pthread->parent_pid == ppid) {
        return true;
    }
    return false;
}

/* list_traversal's callback function. */
static bool init_adopt_a_child(list_elem* pelem, intptr_t pid) {
    struct task_struct* pthread =
        elem2entry(struct task_struct, all_list_tag, pelem);
    if (pthread->parent_pid == pid) {
        pthread->parent_pid = INIT_PID;
    }
    return false;
}

static bool find_hanging_child(list_elem* pelem, intptr_t ppid) {
    struct task_struct* pthread =
        elem2entry(struct task_struct, all_list_tag, pelem);

    if (pthread->parent_pid == ppid && pthread->status == TASK_HANGING) {
        return true;
    }
    return false;
}

/* Wait for any child to exit, store its exit status, reap it and return its
 * pid. Return -1 if there are no children.
 *
 * Interrupts stay off from the check to thread_block: otherwise a child
 * could exit in between, see that we aren't waiting yet, and never wake us.
 */
int32_t sys_wait(int32_t* status) {
    struct task_struct* parent_thread = running_thread();
    INTR_STATUS old_status = close_intr();

    while(1) {
        list_elem* child_elem =
            list_traversal(&thread_all_list, find_hanging_child, parent_thread->pid);

        if (child_elem != NULL) {
            struct task_struct* child_thread =
                elem2entry(struct task_struct, all_list_tag, child_elem);
            if (status != NULL) {
                *status = child_thread->exit_status;
            }

            /* Get pid before PCB is collected. */
            uint16_t child_pid = child_thread->pid;

            thread_exit(child_thread, false);
            set_intr_status(old_status);
            return child_pid;
        }

        /* Check if has child process. */
        child_elem = list_traversal(&thread_all_list, find_child, parent_thread->pid);
        if (child_elem == NULL) {   // Return false if has no process
            set_intr_status(old_status);
            return -1;
        }

        /* Block itself before the child process exit. */
        /* The child process will wake up it. */
        thread_block(TASK_WAITING);
    }
}

static void wake_if_waiting(struct task_struct* pthread) {
    if (pthread != NULL && pthread->status == TASK_WAITING) {
        thread_unblock(pthread);
    }
}

void sys_exit(int32_t status) {
    struct task_struct* child_thread = running_thread();
    child_thread->exit_status = status;
    if (child_thread->pid == INIT_PID) {
        PANIC("sys_exit: init exited");
    }

    /* Release all resource. */
    release_prog_resource(child_thread);

    /* From here until we stop running, a parent must not see us half-way:
     * waking it and becoming HANGING happen together. */
    close_intr();

    /* Adopt all child process to init process, and let init reap the ones
     * that have already exited. */
    list_traversal(&thread_all_list, init_adopt_a_child, child_thread->pid);
    wake_if_waiting(pid2thread(INIT_PID));

    /* Wake up parent if it is waiting. */
    wake_if_waiting(pid2thread(child_thread->parent_pid));

    thread_block(TASK_HANGING);
    PANIC("sys_exit: a dead process was scheduled");
}
