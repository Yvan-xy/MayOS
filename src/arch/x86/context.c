/* i386 thread and trap-frame setup; see arch/context.h. */
#include <system.h>
#include <arch/context.h>
#include <kernel/thread.h>

#define PG_SIZE 4096

extern void intr_exit(void);

/* What switch_to (start.s) pops from a thread's kernel stack: callee-saved
 * registers, then a return address. For a new thread that "returns" into
 * its entry function, whose arguments follow. */
struct thread_stack {
    uint32_t ebp;
    uint32_t ebx;
    uint32_t edi;
    uint32_t esi;

    thread_entry* eip;          // where switch_to returns to

    /* only for a new thread: entry's frame */
    void* unused_retaddr;       // entry never returns
    thread_func* function;
    void* func_arg;
};

// t's trap frame, at the top of its PCB page
static struct regs* trap_frame(struct task_struct* t) {
    return (struct regs*)((uintptr_t)t + PG_SIZE - sizeof(struct regs));
}

struct task_struct* running_thread(void) {
    uint32_t esp;
    __asm__ ("mov %%esp, %0" : "=g" (esp));
    return (struct task_struct*)(esp & 0xfffff000);
}

void arch_init_thread_stack(struct task_struct* t, thread_entry* entry,
                            thread_func* function, void* arg) {
    /* Below the trap frame, which stays reserved: a user process enters
     * ring 3 through it (and the CPU builds it on every trap). In bytes:
     * self_kstack is a uint32_t*, so don't subtract from it directly. */
    t->self_kstack = (uint32_t*)((uintptr_t)trap_frame(t) - sizeof(struct thread_stack));

    struct thread_stack* ts = (struct thread_stack*)t->self_kstack;
    ts->ebp = ts->ebx = ts->edi = ts->esi = 0;
    ts->eip = entry;
    ts->unused_retaddr = NULL;
    ts->function = function;
    ts->func_arg = arg;
}

void arch_init_user_frame(struct task_struct* t) {
    struct regs* frame = trap_frame(t);
    memset(frame, 0, sizeof(*frame));
    frame->gs = 0;
    frame->ds = frame->es = frame->fs = SELECTOR_U_DATA;
    frame->cs = SELECTOR_U_CODE;
    frame->eflags = (EFLAGS_IOPL_0 | EFLAGS_MBS | EFLAGS_IF_1);
    frame->ss = SELECTOR_U_DATA;
}

void arch_return_to_user(struct task_struct* t, uint32_t entry, uint32_t user_sp,
                         uint32_t argc, uint32_t argv) {
    struct regs* frame = trap_frame(t);
    frame->eax = frame->edx = 0;
    frame->esi = frame->edi = frame->ebp = 0;
    frame->ebx = argv;      // crt0 passes ebx/ecx to main as argv/argc
    frame->ecx = argc;
    frame->eip = entry;
    frame->useresp = user_sp;

    __asm__ __volatile__ ("movl %0, %%esp; jmp intr_exit" : : "g" (frame) : "memory");
    __builtin_unreachable();
}

void arch_init_fork_child(struct task_struct* child) {
    struct regs* frame = trap_frame(child);
    frame->eax = 0;     // fork() returns 0 in the child

    /* switch_to pops ebp, ebx, edi, esi (zeros: intr_exit restores the real
     * registers from the frame) and returns into intr_exit. */
    struct thread_stack* ts = (struct thread_stack*)((uintptr_t)frame - 5 * sizeof(uint32_t));
    ts->ebp = ts->ebx = ts->edi = ts->esi = 0;
    ts->eip = (thread_entry*)intr_exit;
    child->self_kstack = (uint32_t*)ts;
}
