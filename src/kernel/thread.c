#include <fs/file.h>
#include <lib/sync.h>
#include <lib/debug.h>
#include <kernel/thread.h>
#include <kernel/memory.h>
#include <lib/printk.h>
#include <kernel/process.h>
#include <kernel/interrupt.h>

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



/* Runs when nothing else can: sleeps until an interrupt makes someone
 * ready. The ready list is checked with interrupts off, so an interrupt
 * that comes after the check stays pending and ends the sleep. */
static void idle(void* arg UNUSED) {
    while(1) {
        thread_block(TASK_BLOCKED);
        close_intr();
        if (list_empty(&thread_ready_list)) {
            arch_idle();    // returns with interrupts on, after one came
        } else {
            open_intr();
        }
    }
}

static bool pgid_in_use(list_elem* elem, intptr_t pgid) {
    struct task_struct* t = elem2entry(struct task_struct, all_list_tag, elem);
    return t->pgdir != NULL && t->pgid == pgid;
}

/* The lowest free pid that isn't some process group's id either: the new
 * process may make a group of its own with it (setpgid), which mustn't
 * join a group whose first process has gone. */
static uint16_t allocate_pid(void) {
    lock_acquire(&pid_pool.pid_lock);
    INTR_STATUS old = close_intr();     // the task list holds still
    int32_t bit_idx = bitmap_scan(&pid_pool.pid_bitmap, 1, SKIP_ZERO);
    while (bit_idx != -1 && list_traversal(&thread_all_list, pgid_in_use,
                                           bit_idx + pid_pool.pid_start) != NULL) {
        bit_idx = bitmap_scan(&pid_pool.pid_bitmap, 1, bit_idx + 1);
    }
    set_intr_status(old);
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
    arch_init_thread_stack(pthread, kernel_thread, function, func_arg);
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

    pthread->self_kstack = (void*)((uintptr_t)pthread + KSTACK_SIZE);
    pthread->priority = prio;
    pthread->ticks = prio;
    pthread->elapsed_ticks = 0;
    pthread->pgdir = NULL;

    pthread->fd_table[0] = CONSOLE_FILE;    // stdin, stdout, stderr
    pthread->fd_table[1] = CONSOLE_FILE;
    pthread->fd_table[2] = CONSOLE_FILE;
    uint8_t fd_idx = 3;
    while (fd_idx < MAX_FILES_OPEN_PER_PROC) {
        pthread->fd_table[fd_idx] = -1;
        ++fd_idx;
    }
    pthread->cwd_inode_number = 0;
    pthread->parent_pid = -1;   // fork sets the real parent
    pthread->pgid = pthread->pid;   // a group of its own; children inherit it
    pthread->stack_magic = STACK_MAGIC;
}

struct task_struct* task_alloc(void) {
    return get_kernel_pages_aligned(KSTACK_SIZE / PG_SIZE, KSTACK_SIZE / PG_SIZE);
}

void task_free(struct task_struct* t) {
    free_kernel_pages(t, KSTACK_SIZE / PG_SIZE);
}

/* Start a thread in kernel, add the thread to the ready list. */
struct task_struct* thread_start(char* name, int prio,
                                 thread_func function, void* args) {
    struct task_struct* thread = task_alloc();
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
    pgd_t* pgdir = thread_over->pgdir;

    /* Its address space (the user pages went at exit). */
    if (pgdir) {
        arch_pgd_destroy(pgdir);
    }

    /* Collect PCB's page. */
    if (thread_over != main_thread) {
        task_free(thread_over);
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

    arch_switch_mm(next);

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
    ASSERT((cur_status == TASK_BLOCKED) || (cur_status == TASK_HANGING) || (cur_status == TASK_WAITING)
           || (cur_status == TASK_STOPPED));
    pthread->interruptible = false;     // whoever woke it took it off its queue
    pthread->wait_queue = NULL;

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

bool thread_wait(list* queue, enum task_status status) {
    ASSERT(get_intr_status() == INTR_OFF);
    struct task_struct* cur = running_thread();
    if (signal_pending(cur)) {
        return false;
    }
    if (queue != NULL) {
        list_append(queue, &cur->general_tag);
    }
    cur->wait_queue = queue;
    cur->interruptible = true;
    thread_block(status);
    return !signal_pending(cur);
}

void thread_wake_all(list* queue) {
    INTR_STATUS old = close_intr();
    while (!list_empty(queue)) {
        thread_unblock(elem2entry(struct task_struct, general_tag, list_pop(queue)));
    }
    set_intr_status(old);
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
#define PS_LINE   (4 * (PS_COLUMN - 1) + TASK_NAME_LEN + 1)   // the columns, the name, '\n'

// str left-aligned in a column PS_COLUMN - 1 wide, at out
static char* ps_column(char* out, const char* str) {
    int len = strlen(str);
    if (len > PS_COLUMN - 1) {
        len = PS_COLUMN - 1;
    }
    memset(out, ' ', PS_COLUMN - 1);
    memcpy(out, str, len);
    return out + PS_COLUMN - 1;
}

static char* ps_int_column(char* out, int32_t value) {
    char num[PS_COLUMN];
    snprintf(num, sizeof(num), "%d", value);
    return ps_column(out, num);
}

static const char* const task_states[] = {
    [TASK_RUNNING] = "RUNNING", [TASK_READY] = "READY", [TASK_BLOCKED] = "BLOCKED",
    [TASK_WAITING] = "WAITING", [TASK_HANGING] = "HANGING", [TASK_DIED] = "DIED",
    [TASK_STOPPED] = "STOPPED",
};

struct ps_buf {
    char* end;          // where the next line goes
    uint32_t room;      // lines that still fit
};

// one thread's line, in list_traversal (interrupts off)
static bool ps_line(list_elem* pelem, intptr_t arg) {
    struct ps_buf* pb = (struct ps_buf*)arg;
    if (pb->room == 0) {
        return true;    // stop: born after we counted
    }
    struct task_struct* t = elem2entry(struct task_struct, all_list_tag, pelem);
    char* out = pb->end;
    out = ps_int_column(out, t->pid);
    out = t->parent_pid == -1 ? ps_column(out, "NULL") : ps_int_column(out, t->parent_pid);
    out = ps_column(out, t->sleeping ? "SLEEPING" : task_states[t->status]);
    out = ps_int_column(out, t->elapsed_ticks);
    ASSERT(strlen(t->name) < TASK_NAME_LEN);
    strcpy(out, t->name);
    out += strlen(t->name);
    *out++ = '\n';
    pb->end = out;
    pb->room--;
    return false;
}

/* Print the task list. The lines are made with interrupts off, so no task
 * can exit and be freed while we read it, then written out: writing may
 * wait (a pipe, a file), and others run meanwhile. */
void sys_ps(void) {
    static const char title[] =
        "PID            PPID           STAT           TICKS          COMMAND\n";
    INTR_STATUS old_status = close_intr();
    uint32_t tasks = list_len(&thread_all_list) + 4;    // and a few born meanwhile
    set_intr_status(old_status);

    char* buf = kmalloc(sizeof(title) + tasks * PS_LINE);
    if (buf == NULL) {
        return;
    }
    strcpy(buf, title);
    struct ps_buf pb = {buf + strlen(title), tasks};
    old_status = close_intr();
    list_traversal(&thread_all_list, ps_line, (intptr_t)&pb);
    set_intr_status(old_status);
    sys_write(FD_STDOUT, buf, pb.end - buf);
    kfree(buf);
}
