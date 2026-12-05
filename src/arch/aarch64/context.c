/* aarch64 thread and trap-frame setup; see kernel/context.h. */
#include <system.h>
#include <arch/cpu.h>
#include <arch/regs.h>
#include <arch/fpsimd.h>
#include <kernel/context.h>
#include <kernel/thread.h>

extern void thread_trampoline(void);
extern void exception_return(void);

/* What switch_to (entry.S) pops from a thread's kernel stack: the
 * callee-saved registers, x30 being where it returns to, the user thread
 * pointer and the FP/SIMD registers. */
struct thread_stack {
    uint64_t x19, x20, x21, x22, x23, x24, x25, x26, x27, x28;
    uint64_t x29;
    uint64_t x30;
    uint64_t tpidr_el0;
    uint64_t unused;
    struct fpsimd_state fp;
};

_Static_assert(sizeof(struct regs) == REGS_SIZE, "entry.S's layout");
_Static_assert(__builtin_offsetof(struct thread_stack, fp) == THREAD_STACK_FP, "entry.S's layout");
_Static_assert(sizeof(struct thread_stack) == THREAD_STACK_SIZE, "entry.S's layout");

const struct fpsimd_state fpsimd_reset = {0};

// t's trap frame, at the top of its kernel stack
struct regs* arch_user_regs(struct task_struct* t) {
    return (struct regs*)((uintptr_t)t + KSTACK_SIZE - sizeof(struct regs));
}

struct task_struct* running_thread(void) {
    uintptr_t sp;
    __asm__ ("mov %0, sp" : "=r" (sp));
    return (struct task_struct*)(sp & ~(uintptr_t)(KSTACK_SIZE - 1));
}

void arch_init_thread_stack(struct task_struct* t, thread_entry* entry,
                            thread_func* function, void* arg) {
    /* Below the trap frame, which stays reserved for user mode. */
    struct thread_stack* ts = (struct thread_stack*)((uintptr_t)arch_user_regs(t) - sizeof(*ts));
    memset(ts, 0, sizeof(*ts));
    ts->x19 = (uintptr_t)function;
    ts->x20 = (uintptr_t)arg;
    ts->x21 = (uintptr_t)entry;
    ts->x30 = (uintptr_t)thread_trampoline;
    t->self_kstack = ts;
}

void arch_init_user_frame(struct task_struct* t) {
    struct regs* frame = arch_user_regs(t);
    memset(frame, 0, sizeof(*frame));
    frame->spsr = 0;    // EL0 with SP_EL0, all exceptions unmasked
}

void arch_return_to_user(struct task_struct* t, uintptr_t entry, uintptr_t user_sp,
                         uintptr_t argc, uintptr_t argv) {
    struct regs* frame = arch_user_regs(t);
    memset(frame->x, 0, sizeof(frame->x));
    frame->x[0] = argc;     // main(argc, argv): crt0 just calls it
    frame->x[1] = argv;
    frame->elr = entry;
    frame->sp = user_sp;
    frame->spsr = 0;
    write_sysreg(0, tpidr_el0);     // nothing of the old program survives exec
    fpsimd_load(&fpsimd_reset);

    __asm__ __volatile__ ("msr daifset, #2\n"
                          "mov sp, %0\n"
                          "b exception_return" : : "r" (frame) : "memory");
    __builtin_unreachable();
}

void arch_init_fork_child(struct task_struct* child) {
    struct regs* frame = arch_user_regs(child);
    frame->x[0] = 0;    // fork() returns 0 in the child

    /* switch_to pops zeros and "returns" into exception_return, which
     * restores the user registers from the frame. */
    struct thread_stack* ts = (struct thread_stack*)((uintptr_t)frame - sizeof(*ts));
    memset(ts, 0, sizeof(*ts));
    ts->x30 = (uintptr_t)exception_return;
    ts->tpidr_el0 = read_sysreg(tpidr_el0);     // runs in the parent:
    fpsimd_save(&ts->fp);                       // these are its registers
    child->self_kstack = ts;
}
