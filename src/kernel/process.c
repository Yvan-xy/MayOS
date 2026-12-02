#include <lib/exec.h>
#include <lib/printk.h>
#include <lib/debug.h>
#include <stdint.h>
#include <kernel/thread.h>
#include <system.h>
#include <kernel/memory.h>
#include <kernel/process.h>
#include <dev/console.h>
#include <kernel/interrupt.h>

/* Thread function of a new user process: set up the frame that enters ring
 * 3 at the top of the PCB page, then load the program at path_ into the
 * process with execv, which returns to user mode through that frame. */
void start_process(void* path_) {
    const char* path = path_;
    struct task_struct* cur = running_thread();

    arch_init_user_frame(cur);
    if (!user_page_add(cur, USER_STACK_PAGE)) {
        PANIC("start_process: no memory for the user stack");
    }

    const char* argv[] = {path, NULL};
    sys_execv(path, argv);     // only returns if the program can't be loaded
    printk("start_process: cannot run %s\n", path);
    PANIC("start_process: exec failed");
}




// create a user process that will run the program at path, but don't
// schedule it yet (see process_start)
struct task_struct* process_create(const char* path, char* name) {
    // PCB allocated in kernel memory pool
    struct task_struct* thread = get_kernel_pages(1);
    if (thread == NULL) {
        return NULL;
    }
    init_thread(thread, name, default_prio);
    thread_create(thread, start_process, (void*)path);
    thread->heap_start = thread->brk = 0;   // exec sets up the heap
    thread->pgdir = arch_pgd_create();
    if (thread->pgdir == NULL) {
        PANIC("process_create: out of kernel memory");
    }
    return thread;
}

// make a process from process_create runnable
void process_start(struct task_struct* thread) {
    INTR_STATUS old_status = close_intr();
    ASSERT(!elem_find(&thread_ready_list, &thread->general_tag));
    list_append(&thread_ready_list, &thread->general_tag);

    ASSERT(!elem_find(&thread_all_list, &thread->all_list_tag));
    list_append(&thread_all_list, &thread->all_list_tag);
    set_intr_status(old_status);
}

// create user process
void process_execute(const char* path, char* name) {
    process_start(process_create(path, name));
}