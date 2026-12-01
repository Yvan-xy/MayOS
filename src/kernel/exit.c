#include <fs/fs.h>
#include <lib/debug.h>
#include <kernel/exit.h>
#include <kernel/memory.h>
#include <kernel/interrupt.h>

#define PG_SIZE 4096
#define INIT_PID 1

/* Free a process's user memory:
 *  1. the physical pages its user page tables map
 *  2. the user page tables themselves
 *  3. its user vaddr bitmap
 * Its page directory must be the active one: PTEs are reached through the
 * recursive mapping of the current page directory. The page directory page
 * itself is freed by thread_exit.
 */
void release_user_memory(struct task_struct* release_thread) {
    uint32_t* pgdir_vaddr = release_thread->pgdir;
    uint16_t user_pde_nr = 768, pde_idx = 0;
    uint32_t pde = 0;
    uint32_t* v_pde_ptr = NULL;     // v stand for var

    uint16_t user_pte_nr = 1024, pte_idx = 0;
    uint32_t pte = 0;
    uint32_t* v_pte_ptr = NULL;

    /* Record the physic address to which the first pte points. */
    uint32_t* first_pte_vaddr_in_pde = NULL;
    uint32_t pg_phy_addr = 0;

    /* Collect page frame. */
    while (pde_idx < user_pde_nr) {
        v_pde_ptr = pgdir_vaddr + pde_idx;
        pde = *v_pde_ptr;
        if (pde & 0x00000001) {
            // if p bit of the pde, then it may have pte.
            first_pte_vaddr_in_pde = pte_ptr(pde_idx * 0x400000);   // 4MB
            pte_idx = 0;
            while (pte_idx < user_pte_nr) {
                v_pte_ptr = first_pte_vaddr_in_pde + pte_idx;
                pte = *v_pte_ptr;
                if (pte & 0x00000001) {
                    /* Clear the physic bitmap. */
                    pg_phy_addr = pte & 0xfffff000;
                    free_a_phy_page(pg_phy_addr);
                }
                pte_idx++;
            }
            /* clear pde physic bitmap. */
            pg_phy_addr = pde & 0xfffff000;
            free_a_phy_page(pg_phy_addr);
        }
        pde_idx++;
    }

    /* Collect the virtual memory pool's physical memory. Round up, like
     * create_user_vaddr_bitmap does when it allocates the bitmap. */
    uint32_t bitmap_pg_cnt = DIV_ROUND_UP(
        release_thread->userprog_vaddr.vaddr_bitmap.bitmap_bytes_len, PG_SIZE);
    uint8_t* user_vaddr_pool_bitmap =
        release_thread->userprog_vaddr.vaddr_bitmap.bits;
    mfree_page(PF_KERNEL, user_vaddr_pool_bitmap, bitmap_pg_cnt);
}

/* Free user's resource: memory (see release_user_memory), opened files and
 * directories. */
static void release_prog_resource(struct task_struct* release_thread) {
    release_user_memory(release_thread);
    close_dir_handles(release_thread->pid);

    /* Close the opened files. */
    uint8_t fd_idx = 3;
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
pid_t sys_wait(int32_t* status) {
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
