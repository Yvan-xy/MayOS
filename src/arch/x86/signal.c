/* i386 syscall entry and signal frames; see kernel/signal.h. */
#include <system.h>
#include <arch/regs.h>
#include <kernel/signal.h>
#include <kernel/thread.h>
#include <kernel/memory.h>
#include <kernel/syscall.h>
#include <kernel/interrupt.h>
#include <mayos/syscall.h>

#define INT80_SIZE      2       // int $0x80: cd 80

/* EFLAGS bits a program may set: CF PF AF ZF SF DF OF. The rest (IF,
 * IOPL, TF, ...) stay the kernel's. */
#define EFLAGS_USER     0x0cd5
#define EFLAGS_DF       0x0400
#define EFLAGS_TF       0x0100

/* int 0x80 (start.s): a trap gate, so interrupts are on as in user mode.
 * The frame's err_code holds the number too, for restarting. */
void x86_syscall(struct regs* r) {
    uint32_t nr = r->eax;
    intptr_t result = syscall_dispatch(nr, r->ebx, r->ecx, r->edx);
    close_intr();
    r->eax = result;
    /* sigreturn's "result" is a restored eax, and uptime's may be any 32
     * bits, ERESTART's too: neither restarts. */
    signal_deliver(r, nr != SYS_SIGRETURN && nr != SYS_UPTIME);
}

intptr_t arch_syscall_result(struct regs* r) {
    return (int32_t)r->eax;
}

void arch_syscall_set_result(struct regs* r, intptr_t value) {
    r->eax = value;
}

void arch_syscall_set_arg0(struct regs* r, uintptr_t value) {
    r->ebx = value;
}

void arch_syscall_restart(struct regs* r) {
    r->eax = r->err_code;
    r->eip -= INT80_SIZE;
}

/* What arch_signal_frame pushes. The handler is entered as if called:
 * the return address on top, then its argument. */
struct sigframe {
    uint32_t restorer;      // the handler's return address
    int32_t sig;            // its argument
    sigset_t blocked;       // to restore at sigreturn
    struct regs regs;       // the interrupted program's registers
    uint8_t fx[512];        // ... and FPU/SSE state (fxsave)
};

/* An fxsave area: the instructions need 16-byte alignment, which the user
 * stack frame doesn't guarantee, so the state goes through one of these. */
struct fx_buf {
    uint8_t bytes[512];
} __attribute__((aligned(16)));

#define FX_MXCSR        24      // offsets in the fxsave area
#define FX_MXCSR_MASK   28

bool arch_signal_frame(struct regs* r, int sig, uintptr_t handler, uintptr_t restorer,
                       sigset_t blocked) {
    /* The ABI wants esp + 4 16-byte aligned at a function's first
     * instruction: at the argument. */
    uintptr_t sp = r->useresp;
    struct sigframe* f = (struct sigframe*)(((sp - sizeof(struct sigframe)) & ~(uintptr_t)15) - 4);
    if ((uintptr_t)f >= sp || !user_range_writable(f, sizeof(*f))) {
        return false;
    }
    struct fx_buf fx;
    __asm__ __volatile__ ("fxsave %0" : "=m" (fx));
    f->restorer = restorer;
    f->sig = sig;
    f->blocked = blocked;
    f->regs = *r;
    memcpy(f->fx, fx.bytes, sizeof(f->fx));

    r->eip = handler;
    r->useresp = (uintptr_t)f;
    r->eflags &= ~(EFLAGS_DF | EFLAGS_TF);  // the ABI wants DF clear at a call
    /* The handler starts with a fresh FPU: default rounding, no
     * exceptions unmasked. */
    uint32_t mxcsr = 0x1f80;
    __asm__ __volatile__ ("fninit; ldmxcsr %0" : : "m" (mxcsr));
    return true;
}

bool arch_signal_return(struct regs* r, sigset_t* blocked) {
    struct sigframe* f = (struct sigframe*)(r->useresp - 4);    // the handler's ret popped one word
    if (!user_range_ok(f, sizeof(*f))) {
        return false;
    }
    const struct regs* s = &f->regs;
    r->edi = s->edi;
    r->esi = s->esi;
    r->ebp = s->ebp;
    r->ebx = s->ebx;
    r->edx = s->edx;
    r->ecx = s->ecx;
    r->eax = s->eax;
    r->eip = s->eip;
    r->useresp = s->useresp;
    r->eflags = (r->eflags & ~EFLAGS_USER) | (s->eflags & EFLAGS_USER);

    /* fxrstor faults on MXCSR bits the CPU doesn't have: keep only those
     * its own fxsave says it does (MXCSR_MASK, 0 meaning 0xffbf). */
    struct fx_buf fx;
    __asm__ __volatile__ ("fxsave %0" : "=m" (fx));
    uint32_t mask, mxcsr;
    memcpy(&mask, fx.bytes + FX_MXCSR_MASK, sizeof(mask));
    memcpy(fx.bytes, f->fx, sizeof(fx.bytes));
    memcpy(&mxcsr, fx.bytes + FX_MXCSR, sizeof(mxcsr));
    mxcsr &= mask != 0 ? mask : 0xffbf;
    memcpy(fx.bytes + FX_MXCSR, &mxcsr, sizeof(mxcsr));
    __asm__ __volatile__ ("fxrstor %0" : : "m" (fx));

    *blocked = f->blocked;
    return true;
}
