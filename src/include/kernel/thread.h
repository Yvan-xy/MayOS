#ifndef MAY_THREAD_H
#define MAY_THREAD_H

#include <lib/list.h>
#include <kernel/memory.h>
#include <stdint.h>
#include <system.h>
#include <kernel/context.h>     // thread_func, running_thread, switch_to

typedef uint16_t pid_t;

extern list thread_ready_list;              // Ready thread list
extern list thread_all_list;

enum task_status {
    TASK_RUNNING,
    TASK_READY,
    TASK_BLOCKED,
    TASK_WAITING,
    TASK_HANGING,
    TASK_DIED
};


#define TASK_NAME_LEN           16
#define MAX_FILES_OPEN_PER_PROC 8


/* PCB(Process Control Block) of process or thread. */
struct task_struct {
    void* self_kstack;        // saved kernel stack pointer, see switch_to
    uint16_t pid;
    enum task_status status;
    char name[TASK_NAME_LEN];
    uint8_t priority;         // Priority of threads
    uint8_t ticks;            // Time scales when running on cpu

    uint32_t elapsed_ticks;   // Elapsed times

    bool sleeping;            // in sys_msleep, until timer_ticks reaches wake_tick
    uint32_t wake_tick;

    int32_t fd_table[MAX_FILES_OPEN_PER_PROC];  // File descriptor array

    list_elem general_tag;    // The node of general list
    list_elem all_list_tag;   // The node of thread_all_list

    pgd_t* pgdir;             // the address space of a process, NULL for a kernel thread

    uintptr_t heap_start;     // user heap: [heap_start, brk), see sys_brk
    uintptr_t brk;

    uint32_t cwd_inode_number;
    int16_t parent_pid;       // parent process pid

    int8_t exit_status;       // The exit status which passes into exit()
    uint32_t stack_magic;     // stack eage mark, used for checking stack overflow
};

#define STACK_MAGIC 0x19870916

/* A PCB and its kernel stack: KSTACK_SIZE bytes, aligned to their size so
 * running_thread() finds the PCB from the stack pointer. */
struct task_struct* task_alloc(void);
void task_free(struct task_struct* t);

struct task_struct* thread_start(char* name, int prio,
                                 thread_func function, void* args);

struct task_struct* pid2thread(int32_t pid);


void thread_init(void);
void thread_start_init(void);
pid_t fork_pid(void);
void release_pid(pid_t pid);
void thread_yield(void);
void thread_block(enum task_status status);
void thread_unblock(struct task_struct* pthread);
void thread_create(struct task_struct* pthread, thread_func function, void* func_arg);
void thread_exit(struct task_struct* thread_over, bool need_schedule);
void init_thread(struct task_struct* pthread, char* name, int prio);
void sys_ps(void);

void schedule();


#endif