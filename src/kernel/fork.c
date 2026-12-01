#include <system.h>
#include <fs/file.h>
#include <lib/debug.h>
#include <lib/printk.h>
#include <kernel/exit.h>
#include <kernel/fork.h>
#include <kernel/thread.h>
#include <kernel/process.h>
#include <kernel/interrupt.h>

#define PG_SIZE 4096

extern void intr_exit(void);

/* Copy the parent's PCB and kernel stack, and give the child its own pid and
 * its own copy of the user vaddr bitmap. */
static int32_t copy_pcb_vaddrbitmap_stack0(struct task_struct* child_thread,
                                           struct task_struct* parent_thread) {
    uint32_t bitmap_pg_cnt = DIV_ROUND_UP(
        parent_thread->userprog_vaddr.vaddr_bitmap.bitmap_bytes_len, PG_SIZE);
    void* vaddr_btmp = get_kernel_pages(bitmap_pg_cnt);
    if (vaddr_btmp == NULL) {
        return -1;
    }

    /* Copy the whole page. u_block_desc stays a copy of the parent's: the
     * child's heap is a copy too (see fix_child_heap_lists). */
    memcpy(child_thread, parent_thread, PG_SIZE);

    /* Init the data */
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

    /* Copy the bitmap of the virtual memory. */
    memcpy(vaddr_btmp, parent_thread->userprog_vaddr.vaddr_bitmap.bits,
           bitmap_pg_cnt * PG_SIZE);
    child_thread->userprog_vaddr.vaddr_bitmap.bits = vaddr_btmp;

    /* The child keeps the parent's name (memcpy above), except init's child:
     * init only forks to run the shell, which is a kernel function and never
     * calls execv to get a name of its own. */
    if (parent_thread->pid == 1) {
        strcpy(child_thread->name, "shell");
    }

    ASSERT(strlen(child_thread->name) < 16);

    return 0;
}

/* The heap free lists are doubly linked through the free blocks themselves
 * (user memory, now copied), but their heads live in the PCB. In the child's
 * copy, the first and last free block still point at the parent's heads.
 * Must run with the child's page directory active. */
static void fix_child_heap_lists(struct task_struct* child_thread,
                                 struct task_struct* parent_thread) {
    int i;
    for (i = 0; i < DESC_CNT; i++) {
        list* parent_list = &parent_thread->u_block_desc[i].free_list;
        list* child_list = &child_thread->u_block_desc[i].free_list;
        if (child_list->head.next == &parent_list->tail) {  // empty list
            list_init(child_list);
            continue;
        }
        child_list->head.next->prev = &child_list->head;
        child_list->tail.prev->next = &child_list->tail;
    }
}

/* Copy every user page of the parent into a new page of the child, then fix
 * the child's heap lists. Returns -1 if memory runs out; whatever was mapped
 * in the child is left for the caller to release.
 *
 * Switches page directories, so the caller must keep interrupts off and hold
 * the pool locks: if this thread blocked, the scheduler would switch back to
 * the parent's page directory behind our back.
 */
static int32_t copy_body_stack3(struct task_struct* child_thread,
                                struct task_struct* parent_thread, void* buf_page) {
    uint8_t* vaddr_btmp = parent_thread->userprog_vaddr.vaddr_bitmap.bits;
    uint32_t btmp_bytes_len = parent_thread->userprog_vaddr.vaddr_bitmap.bitmap_bytes_len;
    uint32_t vaddr_start = parent_thread->userprog_vaddr.vaddr_start;
    uint32_t idx_byte = 0;
    uint32_t idx_bit = 0;
    uint32_t prog_vaddr = 0;

    // find pages in parent process memory
    while ( idx_byte < btmp_bytes_len ) {
        if ( vaddr_btmp[ idx_byte ] ) {
            idx_bit = 0;
            while ( idx_bit < 8 ) {
                if ( ( BITMAP_MASK << idx_bit ) & vaddr_btmp[ idx_byte ] ) {
                    prog_vaddr = ( idx_byte * 8 + idx_bit ) * PG_SIZE + vaddr_start;
                    /* copy parent process user data to child process  */

                    /* 1. copy parent process user data to buf_page,
                    ensure access to parent process data then switch to child process page dir*/
                    memcpy(buf_page, ( void* )prog_vaddr, PG_SIZE);

                    /* 2. switch page dir table to child process */
                    page_dir_activate( child_thread );
                    /* 3. get prog_vaddr */
                    if ( get_a_page_without_opvaddrbitmap( PF_USER, prog_vaddr ) == NULL ) {
                        page_dir_activate( parent_thread );
                        return -1;
                    }

                    /* 4. copy from buf_page to child process memory */
                    memcpy( ( void* )prog_vaddr, buf_page, PG_SIZE );

                    /* 5. recover parent process page dir */
                    page_dir_activate( parent_thread );
                }
                idx_bit++;
            }
        }
        idx_byte++;
    }

    page_dir_activate( child_thread );
    fix_child_heap_lists( child_thread, parent_thread );
    page_dir_activate( parent_thread );
    return 0;
}

// build thread stack for child process and return 0
static void build_child_stack(struct task_struct* child_thread) {
    /* 1. set child process pid as 0 */
    // get child process esp0
    struct regs* intr_0_stack = (struct regs*)((uint32_t)child_thread + PG_SIZE - sizeof(struct regs));
    // set func return value as 0
    intr_0_stack->eax = 0;

    // 2. build thread_stack for switch_to: it pops ebp, ebx, edi, esi (zeros,
    // intr_exit restores the real registers) and returns into intr_exit
    uint32_t* ret_addr_in_thread_stack = (uint32_t*)intr_0_stack - 1;
    uint32_t* esi_ptr_in_thread_stack = (uint32_t*)intr_0_stack - 2;
    uint32_t* edi_ptr_in_thread_stack = (uint32_t*)intr_0_stack - 3;
    uint32_t* ebx_ptr_in_thread_stack = (uint32_t*)intr_0_stack - 4;
    uint32_t* ebp_ptr_in_thread_stack = (uint32_t*)intr_0_stack - 5;

    *ret_addr_in_thread_stack = (uint32_t)intr_exit;
    *ebp_ptr_in_thread_stack = *ebx_ptr_in_thread_stack = *edi_ptr_in_thread_stack = *esi_ptr_in_thread_stack = 0;

    // set build thread_stack stack top as stack which used when switch_to recover
    child_thread->self_kstack = ebp_ptr_in_thread_stack;
}

// the child's fds point at the same open files (and offsets) as the parent's
static void share_open_files(struct task_struct* thread) {
    int32_t local_fd = 3, global_fd = 0;
    while ( local_fd < MAX_FILES_OPEN_PER_PROC ) {
        global_fd = thread->fd_table[ local_fd ];
        ASSERT(global_fd < MAX_FILE_OPEN);
        if ( global_fd != -1 ) {
            file_table[global_fd].fd_refs++;
        }
        local_fd++;
    }
}

/* Make child_thread a copy of parent_thread. On failure everything allocated
 * for the child is freed again, except the PCB page itself. */
static int32_t copy_process(struct task_struct* child_thread,
                            struct task_struct* parent_thread, void* buf_page) {
    // 1. copy PCB, va bitmap, kernel stack
    if ( copy_pcb_vaddrbitmap_stack0( child_thread, parent_thread ) == -1 ) {
        return -1;
    }

    // 2. create page dir for child process
    child_thread->pgdir = create_page_dir();
    if ( child_thread->pgdir == NULL ) {
        uint32_t bitmap_pg_cnt = DIV_ROUND_UP(
            child_thread->userprog_vaddr.vaddr_bitmap.bitmap_bytes_len, PG_SIZE);
        mfree_page( PF_KERNEL, child_thread->userprog_vaddr.vaddr_bitmap.bits, bitmap_pg_cnt );
        release_pid( child_thread->pid );
        return -1;
    }

    // 3. copy user memory
    mem_pools_lock();
    int32_t ret = copy_body_stack3( child_thread, parent_thread, buf_page );
    if ( ret == -1 ) {
        page_dir_activate( child_thread );
        release_user_memory( child_thread );
        page_dir_activate( parent_thread );
    }
    mem_pools_unlock();
    if ( ret == -1 ) {
        mfree_page( PF_KERNEL, child_thread->pgdir, 1 );
        release_pid( child_thread->pid );
        return -1;
    }

    // 4. build child thread stack and modify its pid as 0
    build_child_stack( child_thread );

    // 5. share open files
    share_open_files( child_thread );
    return 0;
}

// fork child process
// shouldn't be called by kernel thread
int32_t sys_fork( void ) {
    struct task_struct* parent_thread = running_thread();
    ASSERT( parent_thread->pgdir != NULL );

    struct task_struct* child_thread = get_kernel_pages(1);  // create PCB for child process
    void* buf_page = get_kernel_pages(1);                     // kernel buffer for copying pages
    if ( child_thread == NULL || buf_page == NULL ) {
        if ( child_thread != NULL ) {
            mfree_page( PF_KERNEL, child_thread, 1 );
        }
        return -1;
    }

    /* Interrupts stay off while copying: copy_body_stack3 switches page
     * directories, and a context switch would switch them back. */
    INTR_STATUS old_status = close_intr();
    int32_t ret = copy_process( child_thread, parent_thread, buf_page );
    if ( ret == 0 ) {
        // schedule child thread
        ASSERT( !elem_find( &thread_ready_list, &child_thread->general_tag ) );
        list_append( &thread_ready_list, &child_thread->general_tag );
        ASSERT( !elem_find( &thread_all_list, &child_thread->all_list_tag ) );
        list_append( &thread_all_list, &child_thread->all_list_tag );
    }
    set_intr_status( old_status );

    mfree_page( PF_KERNEL, buf_page, 1 );
    if ( ret == -1 ) {
        mfree_page( PF_KERNEL, child_thread, 1 );
        printk( "fork: out of memory\n" );
        return -1;
    }
    return child_thread->pid;  // return child pid
}
