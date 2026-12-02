/* aarch64: the kernel's entry from Limine, the exception vectors, the trap
 * frame (struct regs, arch/regs.h) and switch_to. */
#include <arch/regs.h>
#include <arch/layout.h>

/* ------------------------------------------------------------------ entry --
 * Limine jumps here at EL1 with the MMU on (its own page tables), IRQs
 * masked, and SP_EL0 selected as the stack pointer. Switch to SP_EL1 (the
 * one exceptions use) on the main thread's stack, and go to C. */
    .section .text.boot, "ax"
    .global _start
_start:
    msr     spsel, #1
    adrp    x0, boot_stack_top
    add     x0, x0, :lo12:boot_stack_top
    mov     sp, x0
    mov     x29, #0
    mov     x30, #0
    bl      aarch64_main
1:  wfi
    b       1b

/* The main thread's PCB and stack (running_thread() masks the stack
 * pointer, so it is aligned like every other PCB). */
    .section .bss
    .balign KSTACK_SIZE
    .global boot_stack
boot_stack:
    .space  KSTACK_SIZE
boot_stack_top:

/* ---------------------------------------------------------- trap frames --
 * Save every general register, SP_EL0, ELR_EL1 and SPSR_EL1 below sp, as a
 * struct regs. From EL0 the CPU has switched to SP_EL1, which is the top of
 * the thread's kernel stack, so the frame lands at the top of its PCB. */
    .macro kernel_entry
    sub     sp, sp, #REGS_SIZE
    stp     x0, x1, [sp, #16 * 0]
    stp     x2, x3, [sp, #16 * 1]
    stp     x4, x5, [sp, #16 * 2]
    stp     x6, x7, [sp, #16 * 3]
    stp     x8, x9, [sp, #16 * 4]
    stp     x10, x11, [sp, #16 * 5]
    stp     x12, x13, [sp, #16 * 6]
    stp     x14, x15, [sp, #16 * 7]
    stp     x16, x17, [sp, #16 * 8]
    stp     x18, x19, [sp, #16 * 9]
    stp     x20, x21, [sp, #16 * 10]
    stp     x22, x23, [sp, #16 * 11]
    stp     x24, x25, [sp, #16 * 12]
    stp     x26, x27, [sp, #16 * 13]
    stp     x28, x29, [sp, #16 * 14]
    mrs     x21, sp_el0
    mrs     x22, elr_el1
    mrs     x23, spsr_el1
    stp     x30, x21, [sp, #16 * 15]
    stp     x22, x23, [sp, #16 * 16]
    .endm

    .text

/* Restore the frame at sp and return from the exception. IRQs must be
 * masked: an interrupt in here would overwrite ELR_EL1 and SPSR_EL1. Also
 * where a new process (arch_return_to_user) and a forked child
 * (arch_init_fork_child) first enter user mode. */
    .global exception_return
exception_return:
    ldp     x22, x23, [sp, #16 * 16]
    ldp     x30, x21, [sp, #16 * 15]
    msr     elr_el1, x22
    msr     spsr_el1, x23
    msr     sp_el0, x21
    ldp     x0, x1, [sp, #16 * 0]
    ldp     x2, x3, [sp, #16 * 1]
    ldp     x4, x5, [sp, #16 * 2]
    ldp     x6, x7, [sp, #16 * 3]
    ldp     x8, x9, [sp, #16 * 4]
    ldp     x10, x11, [sp, #16 * 5]
    ldp     x12, x13, [sp, #16 * 6]
    ldp     x14, x15, [sp, #16 * 7]
    ldp     x16, x17, [sp, #16 * 8]
    ldp     x18, x19, [sp, #16 * 9]
    ldp     x20, x21, [sp, #16 * 10]
    ldp     x22, x23, [sp, #16 * 11]
    ldp     x24, x25, [sp, #16 * 12]
    ldp     x26, x27, [sp, #16 * 13]
    ldp     x28, x29, [sp, #16 * 14]
    add     sp, sp, #REGS_SIZE
    eret

/* Each handler saves the frame and calls C with it (trap.c, gic.c). */
    .macro handler name, c_function
\name:
    kernel_entry
    mov     x0, sp
    bl      \c_function
    b       exception_return
    .endm

    handler el1_sync, el1_sync_handler
    handler el0_sync, el0_sync_handler
    handler irq_entry, irq_dispatch

/* Exceptions we never expect (FIQ, SError, AArch32, SP_EL0 at EL1). */
    .macro bad_handler id
bad_\id:
    kernel_entry
    mov     x0, sp
    mov     x1, #\id
    bl      bad_exception       // halts
    .endm

    .irp id, 0, 1, 2, 3, 6, 7, 10, 11, 12, 13, 14, 15
    bad_handler \id
    .endr

    .macro ventry target
    .balign 0x80
    b       \target
    .endm

/* The vector table (VBAR_EL1): 16 entries of 0x80 bytes. */
    .balign 2048
    .global vectors
vectors:
    // from EL1 with SP_EL0
    ventry  bad_0
    ventry  bad_1
    ventry  bad_2
    ventry  bad_3
    // from EL1 with SP_EL1: the kernel
    ventry  el1_sync
    ventry  irq_entry
    ventry  bad_6
    ventry  bad_7
    // from EL0 in AArch64: user programs
    ventry  el0_sync
    ventry  irq_entry
    ventry  bad_10
    ventry  bad_11
    // from EL0 in AArch32
    ventry  bad_12
    ventry  bad_13
    ventry  bad_14
    ventry  bad_15

/* ------------------------------------------------------------- threads -- */

/* The FP/SIMD registers, as a struct fpsimd_state (context.c) at \reg:
 * q0-q31, then FPCR and FPSR. Uses x10 and x11. The kernel itself never
 * uses these registers (-mgeneral-regs-only), so while a thread is in the
 * kernel they still hold its program's values. */
    .macro fpsimd_save_to reg
    stp     q0, q1, [\reg, #32 * 0]
    stp     q2, q3, [\reg, #32 * 1]
    stp     q4, q5, [\reg, #32 * 2]
    stp     q6, q7, [\reg, #32 * 3]
    stp     q8, q9, [\reg, #32 * 4]
    stp     q10, q11, [\reg, #32 * 5]
    stp     q12, q13, [\reg, #32 * 6]
    stp     q14, q15, [\reg, #32 * 7]
    stp     q16, q17, [\reg, #32 * 8]
    stp     q18, q19, [\reg, #32 * 9]
    stp     q20, q21, [\reg, #32 * 10]
    stp     q22, q23, [\reg, #32 * 11]
    stp     q24, q25, [\reg, #32 * 12]
    stp     q26, q27, [\reg, #32 * 13]
    stp     q28, q29, [\reg, #32 * 14]
    stp     q30, q31, [\reg, #32 * 15]
    mrs     x10, fpcr
    mrs     x11, fpsr
    str     x10, [\reg, #512]
    str     x11, [\reg, #520]
    .endm

    .macro fpsimd_load_from reg
    ldp     q0, q1, [\reg, #32 * 0]
    ldp     q2, q3, [\reg, #32 * 1]
    ldp     q4, q5, [\reg, #32 * 2]
    ldp     q6, q7, [\reg, #32 * 3]
    ldp     q8, q9, [\reg, #32 * 4]
    ldp     q10, q11, [\reg, #32 * 5]
    ldp     q12, q13, [\reg, #32 * 6]
    ldp     q14, q15, [\reg, #32 * 7]
    ldp     q16, q17, [\reg, #32 * 8]
    ldp     q18, q19, [\reg, #32 * 9]
    ldp     q20, q21, [\reg, #32 * 10]
    ldp     q22, q23, [\reg, #32 * 11]
    ldp     q24, q25, [\reg, #32 * 12]
    ldp     q26, q27, [\reg, #32 * 13]
    ldp     q28, q29, [\reg, #32 * 14]
    ldp     q30, q31, [\reg, #32 * 15]
    ldr     x10, [\reg, #512]
    ldr     x11, [\reg, #520]
    msr     fpcr, x10
    msr     fpsr, x11
    .endm

/* void fpsimd_save(struct fpsimd_state* s), void fpsimd_load(const ... s) */
    .global fpsimd_save
fpsimd_save:
    fpsimd_save_to x0
    ret

    .global fpsimd_load
fpsimd_load:
    fpsimd_load_from x0
    ret

/* void switch_to(struct task_struct* cur, struct task_struct* next)
 * Push a struct thread_stack (context.c): the callee-saved registers,
 * TPIDR_EL0 and the FP/SIMD registers, which belong to user programs. Save
 * sp in cur->self_kstack (offset 0), and pop next's from its saved sp. */
    .global switch_to
switch_to:
    sub     sp, sp, #THREAD_STACK_SIZE
    stp     x19, x20, [sp, #16 * 0]
    stp     x21, x22, [sp, #16 * 1]
    stp     x23, x24, [sp, #16 * 2]
    stp     x25, x26, [sp, #16 * 3]
    stp     x27, x28, [sp, #16 * 4]
    stp     x29, x30, [sp, #16 * 5]
    mrs     x9, tpidr_el0
    str     x9, [sp, #16 * 6]
    add     x9, sp, #THREAD_STACK_FP
    fpsimd_save_to x9
    mov     x9, sp
    str     x9, [x0]
    ldr     x9, [x1]
    mov     sp, x9
    add     x9, sp, #THREAD_STACK_FP
    fpsimd_load_from x9
    ldr     x9, [sp, #16 * 6]
    msr     tpidr_el0, x9
    ldp     x19, x20, [sp, #16 * 0]
    ldp     x21, x22, [sp, #16 * 1]
    ldp     x23, x24, [sp, #16 * 2]
    ldp     x25, x26, [sp, #16 * 3]
    ldp     x27, x28, [sp, #16 * 4]
    ldp     x29, x30, [sp, #16 * 5]
    add     sp, sp, #THREAD_STACK_SIZE
    ret

/* Where a new thread's first switch_to "returns" to: call
 * entry(function, arg), from x21, x19 and x20 (arch_init_thread_stack). */
    .global thread_trampoline
thread_trampoline:
    mov     x0, x19
    mov     x1, x20
    blr     x21
1:  b       1b              // entry never returns
