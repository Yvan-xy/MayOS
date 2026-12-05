#ifndef MAY_KERNEL_CONTEXT_H
#define MAY_KERNEL_CONTEXT_H

/* Threads and trap frames: implemented by each arch
 * (src/arch/<arch>/context.c, and switch_to in its assembly).
 *
 * A thread's PCB and kernel stack share KSTACK_SIZE bytes: the PCB at the
 * bottom, the stack growing down from the top. A process's trap frame (the
 * arch's struct regs) sits at the very top: every trap from user mode saves
 * the user registers there, and the thread returns to user mode through
 * it.
 */

#include <stdint.h>

struct task_struct;

typedef void thread_func(void*);
/* What a new thread runs first, in kernel mode: entry(function, arg). */
typedef void thread_entry(thread_func* function, void* arg);

/* The PCB of the thread running this code. */
struct task_struct* running_thread(void);

/* Switch kernel stacks from cur to next, saving and restoring the
 * registers a C function must preserve. Interrupts are off. */
void switch_to(struct task_struct* cur, struct task_struct* next);

/* Prepare a new thread's stack so that switch_to starts it in
 * entry(function, arg). */
void arch_init_thread_stack(struct task_struct* t, thread_entry* entry,
                            thread_func* function, void* arg);

/* t's trap frame, where its user registers are while it is in the kernel. */
struct regs* arch_user_regs(struct task_struct* t);

/* Set up t's trap frame for its first entry into user mode (user mode,
 * interrupts on); arch_return_to_user fills in where to go. */
void arch_init_user_frame(struct task_struct* t);

/* Leave the kernel for user mode at entry with the stack at user_sp; the
 * program finds argc and argv where the arch's crt0
 * (src/user/arch/<arch>/) expects them. Used by execv, on the current
 * thread. */
void arch_return_to_user(struct task_struct* t, uintptr_t entry, uintptr_t user_sp,
                         uintptr_t argc, uintptr_t argv) __attribute__((noreturn));

/* A forked child (whose PCB and kernel stack, with the parent's trap frame,
 * were just copied) returns from fork() with 0 when it first runs. */
void arch_init_fork_child(struct task_struct* child);

#endif
