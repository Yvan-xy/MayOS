#include <fs/file.h>
#include <lib/sync.h>
#include <lib/debug.h>
#include <kernel/thread.h>
#include <kernel/memory.h>
#include <lib/printk.h>
#include <kernel/process.h>
#include <kernel/interrupt.h>

#define PG_SIZE 4096

struct task_struct* main_thread;     // PCB of the main thread
struct task_struct* idle_thread;     // idle thread
list thread_ready_list;              // Ready thread list
list thread_all_list;                // All thread list
static list_elem* thread_tag;        // Save the node of the list

/* pid bitmap, support 1024 pid */
uint8_t pid_bitmap_bits[128] = {0};

/* pid pool */
struct pid_pool {
    bitmap pid_bitmap;      // pid bitmap
    uint32_t pid_start;     // start pid
    lock pid_lock;          // pid lock
} pid_pool;

extern void switch_to(struct task_struct* cur, struct task_struct* next);


static void idle(void* arg UNUSED) {
    while(1) {
        thread_block(TASK_BLOCKED);
        __asm__ __volatile__ ("sti; hlt" : : : "memory");
    }
}

static uint16_t allocate_pid(void) {
    lock_acquire(&pid_pool.pid_lock);
    int32_t bit_idx = bitmap_scan(&pid_pool.pid_bitmap, 1, SKIP_ZERO);
    if (bit_idx == -1) {
        PANIC("allocate_pid: out of pids");
    }
    bitmap_set(&pid_pool.pid_bitmap, bit_idx, 1);
    lock_release(&pid_pool.pid_lock);
    return (bit_idx + pid_pool.pid_start);
}

void release_pid(pid_t pid) {
    lock_acquire(&pid_pool.pid_lock);
    int32_t bit_idx = pid - pid_pool.pid_start;
    bitmap_set(&pid_pool.pid_bitmap, bit_idx, 0);
    lock_release(&pid_pool.pid_lock);
}

/* Check task's pid */
static bool pid_check(list_elem* pelem, intptr_t pid) {
    struct task_struct* pthread =
        elem2entry(struct task_struct, all_list_tag, pelem);

    if (pthread->pid == pid) {
        return true;
    }
    return false;
}

/* Find the PCB according to the pid. */
struct task_struct* pid2thread(int32_t pid) {
    list_elem* pelem = list_traversal(&thread_all_list, pid_check, pid);
    if (pelem == NULL) {
        return NULL;
    }
    struct task_struct* thread = elem2entry(struct task_struct, all_list_tag, pelem);
    return thread;
}


pid_t fork_pid( void ) {
    return allocate_pid();
}

/* Init the pid pool */
void pid_pool_init(void) {
    pid_pool.pid_start = 1;
    pid_pool.pid_bitmap.bits = pid_bitmap_bits;
    pid_pool.pid_bitmap.bitmap_bytes_len = 128;
    bitmap_init(&pid_pool.pid_bitmap);
    lock_init(&pid_pool.pid_lock);
}

/*  */


/* Get the PCB pointer of the current task. */
struct task_struct* running_thread() {
    uint32_t esp;
    __asm__ ("mov %%esp, %0" : "=g" (esp));
    return (struct task_struct*)(esp & 0xfffff000);
}

/* The callback function to call the thread function
 * We need to reinit the PIC. I don't know why the damn 8259 need
 * to reinit.
 */
static void kernel_thread(thread_func* function, void* func_arg) {
    // pic_init();
    open_intr();
    function(func_arg);
}

/* Create a new thread, set the thread function and arguments.
 * Init the thread stack. Set eip to kernel_thread.
 *
 * Kernel stack layout from the top of the PCB page down: a struct regs that
 * start_process fills to enter ring 3 (and where the CPU puts the frame on
 * every later trap from ring 3), then the thread_stack switch_to starts from.
 */
void thread_create(struct task_struct* pthread,
                   thread_func function, void* func_arg) {
    /* Reserve the space of the interrupt frame and of thread_stack, in bytes
     * (self_kstack is a uint32_t*, so don't subtract from it directly). */
    pthread->self_kstack = (uint32_t*)((uintptr_t)pthread + PG_SIZE
                                       - sizeof(struct regs)
                                       - sizeof(struct thread_stack));

    struct thread_stack* kthread_stack = (struct thread_stack*)pthread->self_kstack;
    kthread_stack->eip = kernel_thread;
    kthread_stack->function = function;
    kthread_stack->func_arg = func_arg;

    kthread_stack->ebp = kthread_stack->ebx = 0;
    kthread_stack->esi = kthread_stack->edi = 0;
}

/* Init the thread, set the priority and ticks, init the stack pointer and status. */
void init_thread(struct task_struct* pthread, char* name, int prio) {
    memset(pthread, 0, sizeof(struct task_struct));
    pthread->pid = allocate_pid();
    strcpy(pthread->name, name);
    if (pthread == main_thread) {
        pthread->status = TASK_RUNNING;
    } else {
        pthread->status = TASK_READY;
    }

    pthread->self_kstack = (uint32_t*)((uintptr_t)pthread + PG_SIZE);
    pthread->priority = prio;
    pthread->ticks = prio;
    pthread->elapsed_ticks = 0;
    pthread->pgdir = NULL;

    pthread->fd_table[0] = 0;
    pthread->fd_table[1] = 1;
    pthread->fd_table[2] = 2;
    uint8_t fd_idx = 3;
    while (fd_idx < MAX_FILES_OPEN_PER_PROC) {
        pthread->fd_table[fd_idx] = -1;
        ++fd_idx;
    }
    pthread->cwd_inode_number = 0;
    pthread->parent_pid = -1;   // fork sets the real parent
    pthread->stack_magic = STACK_MAGIC;
}

/* Start a thread in kernel, add the thread to the ready list. */
struct task_struct* thread_start(char* name, int prio,
                                 thread_func function, void* args) {
    struct task_struct* thread = get_kernel_pages(1);
    init_thread(thread, name, prio);
    thread_create(thread, function, args);

    /* Make sure that the task is not in list. */
    ASSERT(!elem_find(&thread_ready_list, &thread->general_tag));
    /* Append the task into the list. */
    list_append(&thread_ready_list, &thread->general_tag);

    /* Make sure that the task is not in list. */
    ASSERT(!elem_find(&thread_all_list, &thread->all_list_tag));
    /* Append the task into the list. */
    list_append(&thread_all_list, &thread->all_list_tag);

    return thread;
}

/* Collect thread_over's pcb and page table. Remove it from schedule list.
 *
 * The PCB page is also the thread's kernel stack, so it can only be freed by
 * another thread (sys_wait reaping a child). The main thread is the one
 * exception: its PCB isn't from the kernel pool and is never freed.
 */
void thread_exit(struct task_struct* thread_over, bool need_schedule) {
    INTR_STATUS old_status = close_intr();
    ASSERT(thread_over == main_thread || thread_over != running_thread());
    thread_over->status = TASK_DIED;

    /* If thread_over is not current thread, it maybe in the ready list. */
    if (elem_find(&thread_ready_list, &thread_over->general_tag)) {
        list_remove(&thread_over->general_tag);
    }

    /* Remove from all_thread_list. */
    list_remove(&thread_over->all_list_tag);

    /* Read what we need before the PCB page goes away. */
    pid_t pid = thread_over->pid;
    uint32_t* pgdir = thread_over->pgdir;

    /* Collect page table if it is process. */
    if (pgdir) {
        mfree_page(PF_KERNEL, pgdir, 1);
    }

    /* Collect PCB's page. */
    if (thread_over != main_thread) {
        mfree_page(PF_KERNEL, thread_over, 1);
    }

    /* Return pid */
    release_pid(pid);

    if (need_schedule) {
        schedule();
        PANIC("thread_exit: should not be here\n");
    }
    set_intr_status(old_status);
}

volatile void make_main_thread(void) {
    main_thread = running_thread();
    init_thread(main_thread, "main", 31);

    ASSERT(!elem_find(&thread_all_list, &main_thread->all_list_tag));
    list_append(&thread_all_list, &main_thread->all_list_tag);
}

void schedule() {
    ASSERT(get_intr_status() == INTR_OFF);

    struct task_struct* cur = running_thread();
    if (cur->status == TASK_RUNNING) {
        ASSERT(!elem_find(&thread_ready_list, &cur->general_tag));
        list_append(&thread_ready_list, &cur->general_tag);
        cur->ticks = cur->priority;
        cur->status = TASK_READY;
    } else {
        /* Do nothing */
    }

    // if no running thread, then unblock idle
    if (list_empty(&thread_ready_list)) {
        thread_unblock(idle_thread);
    }

    ASSERT(!list_empty(&thread_ready_list));    // The ready list shouldn't be empty
    thread_tag = NULL;  // Clear the thread_tag

    thread_tag = list_pop(&thread_ready_list);
    struct task_struct* next = elem2entry(struct task_struct, general_tag, thread_tag);
    next->status = TASK_RUNNING;

    process_activate(next);

    switch_to(cur, next);
}

/* The first user process, running /bin/init. Created first so that it gets
 * pid 1, but only made runnable by thread_start_init(), once the kernel is
 * fully initialised: it is loaded from the filesystem. */
static struct task_struct* init_process;

void thread_init(void) {
    list_init(&thread_all_list);
    list_init(&thread_ready_list);
    pid_pool_init();

    init_process = process_create("/bin/init", "init");
    ASSERT(init_process != NULL && init_process->pid == 1);

    make_main_thread();

    idle_thread = thread_start("idle", 10, idle, NULL);
}

void thread_start_init(void) {
    process_start(init_process);
}

/* Block the thread. */
void thread_block(enum task_status status) {
    /* Check if blocking status. */
    ASSERT((status == TASK_BLOCKED) || (status == TASK_HANGING) || (status == TASK_WAITING));

    INTR_STATUS intr_status = close_intr(); // close interrupt

    struct task_struct* cur_task = running_thread();
    cur_task->status = status;

    schedule();
    // pic_init();

    // This status is set only when the thread is unblocked.
    set_intr_status(intr_status);
}

/* Unblock the thread. */
void thread_unblock(struct task_struct* pthread) {
    INTR_STATUS intr_status = close_intr();     // Close the interrupt, atom operation

    /* Check if current status is blocked. */
    enum task_status cur_status = pthread->status;
    ASSERT((cur_status == TASK_BLOCKED) || (cur_status == TASK_HANGING) || (cur_status == TASK_WAITING));

    if (cur_status != TASK_READY) {
        /* The blocked thread shouldn't be in the ready list. */
        ASSERT(!elem_find(&thread_ready_list, &pthread->general_tag));
        if (elem_find(&thread_ready_list, &pthread->general_tag)) {
            PANIC("thread_unblock: blocked thread in ready list");
        }

        list_push(&thread_ready_list, &pthread->general_tag);   // Push the thread to the list head

        pthread->status = TASK_READY;   // Update its status to TASK_READY.
    }
    set_intr_status(intr_status);   // Recover the interrupt status.
}

// yield thread, release CPU and switch to other thread
void thread_yield(void) {
    struct task_struct* cur = running_thread();
    INTR_STATUS old_status = close_intr();
    ASSERT(!elem_find(&thread_ready_list, &cur->general_tag));
    list_append(&thread_ready_list, &cur->general_tag);
    cur->status = TASK_READY;
    schedule();
    set_intr_status(old_status);
}

#define PS_COLUMN 16

// print str left-aligned in a PS_COLUMN-wide column
static void pad_print_str(const char* str) {
    char buf[PS_COLUMN];
    int len = strlen(str);
    if (len > PS_COLUMN - 1) {
        len = PS_COLUMN - 1;
    }
    memset(buf, ' ', PS_COLUMN);
    memcpy(buf, str, len);
    sys_write(FD_STDOUT, buf, PS_COLUMN - 1);
}

static void pad_print_int(int32_t value) {
    char buf[PS_COLUMN];
    sprintf(buf, "%d", value);
    pad_print_str(buf);
}

// print thread info in list_traversal
static bool elem2thread_info( list_elem* pelem, intptr_t arg UNUSED ) {
    struct task_struct* pthread = elem2entry(struct task_struct, all_list_tag, pelem);

    pad_print_int( pthread->pid );

    if ( pthread->parent_pid == -1 ) {
        pad_print_str( "NULL" );
    } else {
        pad_print_int( pthread->parent_pid );
    }

    switch ( pthread->status ) {
    case TASK_RUNNING:
        pad_print_str( "RUNNING" );
        break;
    case TASK_READY:
        pad_print_str( "READY" );
        break;
    case TASK_BLOCKED:
        pad_print_str( "BLOCKED" );
        break;
    case TASK_WAITING:
        pad_print_str( "WAITING" );
        break;
    case TASK_HANGING:
        pad_print_str( "HANGING" );
        break;
    case TASK_DIED:
        pad_print_str( "DIED" );
        break;
    }
    pad_print_int( pthread->elapsed_ticks );

    // name (< TASK_NAME_LEN chars) + '\n' + NUL
    char out_name[ TASK_NAME_LEN + 1 ];
    ASSERT( strlen( pthread->name ) < TASK_NAME_LEN );
    strcpy( out_name, pthread->name );
    strcat( out_name, "\n" );
    sys_write( FD_STDOUT, out_name, strlen( out_name ) );
    return false;  // continue traversal
}


// print task list
void sys_ps( void ) {
    char* ps_title = "PID            PPID           STAT           TICKS          COMMAND\n";
    sys_write( FD_STDOUT, ps_title, strlen( ps_title ) );
    list_traversal( &thread_all_list, elem2thread_info, 0 );
}