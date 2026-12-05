/* aarch64 synchronous exceptions (entry.S saves the frame): syscalls and
 * faults from user programs, and kernel faults. */
#include <system.h>
#include <lib/printk.h>
#include <arch/cpu.h>
#include <arch/regs.h>
#include <kernel/exit.h>
#include <kernel/thread.h>
#include <kernel/memory.h>
#include <kernel/syscall.h>
#include <kernel/interrupt.h>
#include <mayos/syscall.h>

// ESR_EL1.EC: the exception class
#define EC_UNKNOWN      0x00
#define EC_FP           0x07    // FP/SIMD use while CPACR_EL1 traps it
#define EC_SVE          0x19    // SVE use: we don't enable it
#define EC_SVC64        0x15
#define EC_FP_EXC       0x2c    // a trapped FP exception
#define EC_IABT_LOW     0x20
#define EC_IABT_CUR     0x21
#define EC_PC_ALIGN     0x22
#define EC_DABT_LOW     0x24
#define EC_DABT_CUR     0x25
#define EC_SP_ALIGN     0x26
#define EC_BRK          0x3c

#define ESR_WNR         (1 << 6)    // a data abort's: it was a write

static const char* ec_name(uint32_t ec) {
    switch (ec) {
    case EC_UNKNOWN:  return "Undefined Instruction";
    case EC_FP:       return "FP/SIMD Instruction";
    case EC_SVE:      return "SVE Instruction";
    case EC_IABT_LOW:
    case EC_IABT_CUR: return "Instruction Abort";
    case EC_PC_ALIGN: return "PC Alignment Fault";
    case EC_DABT_LOW:
    case EC_DABT_CUR: return "Data Abort";
    case EC_SP_ALIGN: return "SP Alignment Fault";
    case EC_BRK:      return "Breakpoint";
    case EC_FP_EXC:   return "FP Exception";
    default:          return "Exception";
    }
}

// the signal that kills a program for exception class ec
static int ec_signal(uint32_t ec) {
    switch (ec) {
    case EC_IABT_LOW:
    case EC_DABT_LOW: return SIGSEGV;
    case EC_PC_ALIGN:
    case EC_SP_ALIGN: return SIGBUS;
    case EC_BRK:      return SIGTRAP;
    case EC_FP_EXC:   return SIGFPE;
    default:          return SIGILL;
    }
}

/* From a user program: a syscall (svc #0: number in x8, arguments in
 * x0-x2, result in x0), or a fault that kills it by a signal, like a
 * crashing program on any other OS. */
void el0_sync_handler(struct regs* r) {
    uint64_t esr = read_sysreg(esr_el1);
    uint32_t ec = esr >> 26;
    if (ec == EC_SVC64) {
        uint64_t nr = r->x[8];
        r->orig_x0 = r->x[0];   // for restarting it
        arch_intr_enable();
        intptr_t result = syscall_dispatch(nr, r->x[0], r->x[1], r->x[2]);
        arch_intr_disable();    // exception_return must not be interrupted
        r->x[0] = result;
        signal_deliver(r, nr != SYS_SIGRETURN);     // sigreturn's "result" is a restored x0
        return;
    }

    uint64_t far = read_sysreg(far_el1);    // before anything can change it
    if (ec == EC_DABT_LOW || ec == EC_IABT_LOW) {
        bool write = ec == EC_DABT_LOW && (esr & ESR_WNR);
        arch_intr_enable();     // like a syscall: the pools' locks may block
        bool handled = user_page_fault(far, write);
        arch_intr_disable();
        if (handled) {
            signal_deliver(r, false);
            return;     // eret retries the instruction
        }
    }

    struct task_struct* cur = running_thread();
    printk("\n[kernel] %s (pid %d) killed: %s at pc=%p, esr=0x%x, far=%p\n",
           cur->name, cur->pid, ec_name(ec), (void*)r->elr, (uint32_t)esr, (void*)far);
    arch_intr_enable();     // exiting runs in process context, like a syscall
    exit_process(EXIT_SIGNALED(ec_signal(ec)));
}

static void dump(struct regs* r, const char* what) {
    char buf[160];
    struct task_struct* cur = running_thread();
    snprintf(buf, sizeof(buf), "\n%s Exception. System Halted!\n", what);
    puts(buf);
    snprintf(buf, sizeof(buf), "  esr=0x%x elr=%p far=%p spsr=0x%x\n", (uint32_t)read_sysreg(esr_el1),
            (void*)r->elr, (void*)read_sysreg(far_el1), (uint32_t)r->spsr);
    puts(buf);
    int i;
    for (i = 0; i < 31; i += 2) {
        if (i == 30) {
            snprintf(buf, sizeof(buf), "  x30=%p sp_el0=%p\n", (void*)r->x[30], (void*)r->sp);
        } else {
            snprintf(buf, sizeof(buf), "  x%d=%p x%d=%p\n", i, (void*)r->x[i], i + 1, (void*)r->x[i + 1]);
        }
        puts(buf);
    }
    snprintf(buf, sizeof(buf), "  task=%s pid=%d\n", cur->name, cur->pid);
    puts(buf);
}

/* From the kernel itself: a bug. Don't take the console lock: its holder
 * may be what broke. */
void el1_sync_handler(struct regs* r) {
    dump(r, ec_name(read_sysreg(esr_el1) >> 26));
    arch_halt();
}

void bad_exception(struct regs* r, uint64_t vector) {
    char what[40];
    snprintf(what, sizeof(what), "Unexpected (vector %d)", (int)vector);
    dump(r, what);
    arch_halt();
}
