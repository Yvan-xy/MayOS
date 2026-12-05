#include <system.h>
#include <fs/file.h>
#include <lib/debug.h>
#include <lib/printk.h>
#include <kernel/exit.h>
#include <kernel/fork.h>
#include <kernel/thread.h>
#include <kernel/process.h>
#include <kernel/interrupt.h>

/* Copy the parent's PCB and kernel stack, and give the child its own pid. */
static void copy_pcb_stack0(struct task_struct* child_thread,
                            struct task_struct* parent_thread) {
    /* Copy the PCB and kernel stack: the child starts with the parent's
     * fields, including its heap bounds (the heap pages are copied too). */
    memcpy(child_thread, parent_thread, KSTACK_SIZE);

    child_thread->pid = fork_pid();
    child_thread->elapsed_ticks = 0;
    child_thread->status = TASK_READY;
    child_thread->ticks = child_thread->priority;
    child_thread->parent_pid = parent_thread->pid;
    child_thread->general_tag.prev = NULL;
    child_thread->general_tag.next = NULL;
    child_thread->all_list_tag.prev = NULL;
    child_thread->all_list_tag.next = NULL;
    child_thread->pgdir = NULL;
    signal_fork(child_thread);      // same actions, mask and group; nothing pending

    /* The child keeps the parent's name (memcpy above) until it calls execv. */
    ASSERT(strlen(child_thread->name) < 16);
}

// the child's fds point at the same open files (and offsets) as the parent's
static void share_open_files(struct task_struct* thread) {
    int32_t local_fd;
    for (local_fd = 0; local_fd < MAX_FILES_OPEN_PER_PROC; local_fd++) {
        int32_t global_fd = thread->fd_table[local_fd];
        ASSERT(global_fd < MAX_FILE_OPEN);
        if (global_fd != -1) {
            file_dup(global_fd);
        }
    }
}

/* Make child_thread a copy of parent_thread. On failure everything allocated
 * for the child is freed again, except the PCB page itself. */
static int32_t copy_process(struct task_struct* child_thread,
                            struct task_struct* parent_thread) {
    // 1. copy PCB, kernel stack
    copy_pcb_stack0( child_thread, parent_thread );

    // 2. create page dir for child process
    pgd_t* pgdir = arch_pgd_create();
    if ( pgdir == NULL ) {
        release_pid( child_thread->pid );
        return -1;
    }
    child_thread->pgdir = pgdir;

    // 3. copy user memory
    if ( !user_pages_share( parent_thread, child_thread ) ) {
        user_pages_release( child_thread );
        arch_pgd_destroy( pgdir );
        release_pid( child_thread->pid );
        return -1;
    }

    // 4. build child thread stack and modify its pid as 0
    arch_init_fork_child( child_thread );

    // 5. share open files
    share_open_files( child_thread );
    return 0;
}

// fork child process
// shouldn't be called by kernel thread
int32_t sys_fork( void ) {
    struct task_struct* parent_thread = running_thread();
    ASSERT( parent_thread->pgdir != NULL );

    struct task_struct* child_thread = task_alloc();  // create PCB for child process
    if ( child_thread == NULL ) {
        return -1;
    }

    if ( copy_process( child_thread, parent_thread ) == -1 ) {
        task_free( child_thread );
        printk( "fork: out of memory\n" );
        return -1;
    }

    // schedule child thread
    INTR_STATUS old_status = close_intr();
    ASSERT( !elem_find( &thread_ready_list, &child_thread->general_tag ) );
    list_append( &thread_ready_list, &child_thread->general_tag );
    ASSERT( !elem_find( &thread_all_list, &child_thread->all_list_tag ) );
    list_append( &thread_all_list, &child_thread->all_list_tag );
    set_intr_status( old_status );
    return child_thread->pid;  // return child pid
}
