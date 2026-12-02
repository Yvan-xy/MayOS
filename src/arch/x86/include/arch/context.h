#ifndef MAY_ARCH_CONTEXT_H
#define MAY_ARCH_CONTEXT_H

/* Thread and trap-frame setup (arch/x86/context.c, switch_to in start.s).
 *
 * A thread's PCB is one page; its kernel stack grows down from the top of
 * that page. A process's trap frame (struct regs) sits at the very top:
 * the CPU and start.s build it on every trap from user mode, and the thread
 * returns to user mode through it (intr_exit).
 */

#include <stdint.h>

struct task_struct;

typedef void thread_func(void*);
/* What a new thread runs first, in kernel mode: entry(function, arg). */
typedef void thread_entry(thread_func* function, void* arg);

/* The PCB of the thread running this code. */
struct task_struct* running_thread(void);

/* Switch kernel stacks from cur to next (start.s). */
void switch_to(struct task_struct* cur, struct task_struct* next);

/* Prepare a new thread's stack so that switch_to starts it in
 * entry(function, arg). */
void arch_init_thread_stack(struct task_struct* t, thread_entry* entry,
                            thread_func* function, void* arg);

/* Set up t's trap frame for its first entry into user mode (user segments,
 * interrupts on); arch_return_to_user fills in where to go. */
void arch_init_user_frame(struct task_struct* t);

/* Leave the kernel for user mode at entry with the stack at user_sp; the
 * program finds argc and argv where crt0 (src/user/arch/x86/crt0.s) expects them.
 * Used by execv, on the current thread. */
void arch_return_to_user(struct task_struct* t, uintptr_t entry, uintptr_t user_sp,
                         uintptr_t argc, uintptr_t argv) __attribute__((noreturn));

/* A forked child (whose PCB page, with the parent's trap frame, was just
 * copied) returns from fork() with 0 when it first runs. */
void arch_init_fork_child(struct task_struct* child);

#endif
