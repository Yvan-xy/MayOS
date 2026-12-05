#ifndef MAY_KERNEL_ARCH_H
#define MAY_KERNEL_ARCH_H

/* What an architecture (src/arch/<arch>/) provides to the generic kernel.
 *
 * Headers, in src/arch/<arch>/include/arch/:
 *   layout.h    the memory map (see kernel/mmu.h)
 *   cpu.h       arch_intr_enable/disable/enabled, arch_idle, arch_halt,
 *               arch_dma_barrier, arch_sync_icache
 *   regs.h      struct regs, the trap frame
 *   elf.h       ELF_CLASS and ELF_MACHINE of its programs
 * Functions:
 *   kernel/mmu.h        page tables
 *   kernel/context.h    thread stacks, trap frames, switch_to
 *   kernel/signal.h     signal frames, restarting a syscall
 *   kernel/interrupt.h  irq_register
 *   below               start-up
 * And src/arch/<arch>/arch.mk for the build (see the top Makefile), and
 * src/user/arch/<arch>/ for user programs: crt0, syscall_arch.h and
 * systest's arch_test.h.
 * Boot: the arch's entry code sets up the direct map and the console
 * outputs, fills in boot_info and calls kernel_main().
 */

/* Its trap paths call syscall_dispatch for a syscall, user_page_fault for
 * a page fault from user mode, and signal_deliver on the way back to user
 * mode. */

/* CPU tables, exception vectors and the interrupt controller. Runs first in
 * kernel_main, with interrupts off; it can't allocate memory. */
void arch_init(void);

/* The timer and the devices: console input, disks. Runs once threads exist
 * and interrupts are on (drivers may wait for their device's interrupt). */
void arch_init_devices(void);

#endif
