/* aarch64 signal frames and syscall restarts; see kernel/signal.h. */
#include <system.h>
#include <arch/regs.h>
#include <arch/fpsimd.h>
#include <kernel/signal.h>
#include <kernel/memory.h>

#define SVC_SIZE        4
#define SPSR_NZCV       0xf0000000ul    // the condition flags: all a program may set

/* FPCR and FPSR bits a program may set: AHP DN FZ RMode FZ16 and the trap
 * enables; the cumulative flags QC IDC IXC UFC OFC DZC IOC. */
#define FPCR_USER       0x07c89f00ul
#define FPSR_USER       0x0800009ful

intptr_t arch_syscall_result(struct regs* r) {
    return r->x[0];
}

void arch_syscall_set_result(struct regs* r, intptr_t value) {
    r->x[0] = value;
}

/* x8 still holds the number; x0 got the result, so put the argument back. */
void arch_syscall_set_arg0(struct regs* r, uintptr_t value) {
    r->orig_x0 = value;     // restarting copies it to x0
}

void arch_syscall_restart(struct regs* r) {
    r->x[0] = r->orig_x0;
    r->elr -= SVC_SIZE;
}

/* What arch_signal_frame pushes, at the handler's stack pointer. */
struct sigframe {
    struct regs regs;           // the interrupted program's registers
    uint64_t blocked;           // to restore at sigreturn
    uint64_t unused;
    struct fpsimd_state fp;     // its FP/SIMD registers
};

bool arch_signal_frame(struct regs* r, int sig, uintptr_t handler, uintptr_t restorer,
                       sigset_t blocked) {
    struct sigframe* f = (struct sigframe*)((r->sp - sizeof(struct sigframe)) & ~(uintptr_t)15);
    if ((uintptr_t)f >= r->sp || !user_range_writable(f, sizeof(*f))) {
        return false;
    }
    struct fpsimd_state fp;
    fpsimd_save(&fp);
    f->regs = *r;
    f->blocked = blocked;
    memcpy(&f->fp, &fp, sizeof(fp));

    r->x[0] = sig;              // handler(sig)
    r->x[30] = restorer;        // ... returns there
    r->sp = (uintptr_t)f;
    r->elr = handler;
    fpsimd_load(&fpsimd_reset); // and starts with a fresh FP state
    return true;
}

bool arch_signal_return(struct regs* r, sigset_t* blocked) {
    struct sigframe* f = (struct sigframe*)r->sp;
    if (!user_range_ok(f, sizeof(*f))) {
        return false;
    }
    memcpy(r->x, f->regs.x, sizeof(r->x));
    r->sp = f->regs.sp;
    r->elr = f->regs.elr;
    r->spsr = f->regs.spsr & SPSR_NZCV;     // EL0, nothing masked

    struct fpsimd_state fp;
    memcpy(&fp, &f->fp, sizeof(fp));
    fp.fpcr &= FPCR_USER;
    fp.fpsr &= FPSR_USER;
    fpsimd_load(&fp);

    *blocked = f->blocked;
    return true;
}
