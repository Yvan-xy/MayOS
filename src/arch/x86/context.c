/* i386 thread and trap-frame setup; see arch/context.h. */
#include <system.h>
#include <kernel/context.h>
#include <arch/regs.h>
#include <arch/segment.h>
#include <kernel/thread.h>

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

/* The x87/SSE state of a switched-out thread, right below its
 * thread_stack (switch_to, start.s): fxsave needs 16-byte alignment. */
struct fx_area {
    uint8_t fxsave[512];
    struct thread_stack* gpr_frame;     // the thread_stack above
    uint8_t unused[12];
} __attribute__((aligned(16)));

_Static_assert(sizeof(struct fx_area) == 528, "start.s's FX_AREA_SIZE");

/* A new program's FPU state, as after fninit: all exceptions masked,
 * round to nearest (control word 0x037f, MXCSR 0x1f80). */
static const struct fx_area fx_reset = {
    .fxsave = { [0] = 0x7f, [1] = 0x03, [24] = 0x80, [25] = 0x1f },
};

// the fx_area for the thread_stack at ts
static struct fx_area* fx_below(struct thread_stack* ts) {
    struct fx_area* fx = (struct fx_area*)
        (((uintptr_t)ts - sizeof(struct fx_area)) & ~(uintptr_t)15);
    fx->gpr_frame = ts;
    return fx;
}

// t's trap frame, at the top of its kernel stack
struct regs* arch_user_regs(struct task_struct* t) {
    return (struct regs*)((uintptr_t)t + KSTACK_SIZE - sizeof(struct regs));
}

struct task_struct* running_thread(void) {
    uint32_t esp;
    __asm__ ("mov %%esp, %0" : "=g" (esp));
    return (struct task_struct*)(esp & ~(KSTACK_SIZE - 1));
}

void arch_init_thread_stack(struct task_struct* t, thread_entry* entry,
                            thread_func* function, void* arg) {
    /* Below the trap frame, which stays reserved: a user process enters
     * ring 3 through it (and the CPU builds it on every trap). */
    t->self_kstack = (void*)((uintptr_t)arch_user_regs(t) - sizeof(struct thread_stack));

    struct thread_stack* ts = (struct thread_stack*)t->self_kstack;
    ts->ebp = ts->ebx = ts->edi = ts->esi = 0;
    ts->eip = entry;
    ts->unused_retaddr = NULL;
    ts->function = function;
    ts->func_arg = arg;

    struct fx_area* fx = fx_below(ts);
    memcpy(fx->fxsave, fx_reset.fxsave, sizeof(fx->fxsave));
    t->self_kstack = fx;
}

void arch_init_user_frame(struct task_struct* t) {
    struct regs* frame = arch_user_regs(t);
    memset(frame, 0, sizeof(*frame));
    frame->gs = 0;
    frame->ds = frame->es = frame->fs = SELECTOR_U_DATA;
    frame->cs = SELECTOR_U_CODE;
    frame->eflags = (EFLAGS_IOPL_0 | EFLAGS_MBS | EFLAGS_IF_1);
    frame->ss = SELECTOR_U_DATA;
}

void arch_return_to_user(struct task_struct* t, uintptr_t entry, uintptr_t user_sp,
                         uintptr_t argc, uintptr_t argv) {
    struct regs* frame = arch_user_regs(t);
    frame->eax = frame->edx = 0;
    frame->esi = frame->edi = frame->ebp = 0;
    frame->ebx = argv;      // crt0 passes ebx/ecx to main as argv/argc
    frame->ecx = argc;
    frame->eip = entry;
    frame->useresp = user_sp;
    __asm__ __volatile__ ("fxrstor %0" : : "m" (fx_reset));    // a fresh FPU for the program

    __asm__ __volatile__ ("movl %0, %%esp; jmp intr_exit" : : "g" (frame) : "memory");
    __builtin_unreachable();
}

void arch_init_fork_child(struct task_struct* child) {
    struct regs* frame = arch_user_regs(child);
    frame->eax = 0;     // fork() returns 0 in the child

    /* switch_to pops ebp, ebx, edi, esi (zeros: intr_exit restores the real
     * registers from the frame) and returns into intr_exit. */
    struct thread_stack* ts = (struct thread_stack*)((uintptr_t)frame - 5 * sizeof(uint32_t));
    ts->ebp = ts->ebx = ts->edi = ts->esi = 0;
    ts->eip = (thread_entry*)intr_exit;

    // this runs in the parent: the FPU holds its program's state
    struct fx_area* fx = fx_below(ts);
    __asm__ __volatile__ ("fxsave %0" : "=m" (fx->fxsave));
    child->self_kstack = fx;
}
