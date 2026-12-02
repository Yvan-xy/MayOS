#ifndef MAY_KERNEL_ARCH_H
#define MAY_KERNEL_ARCH_H

/* What an architecture (src/arch/<arch>/) provides to the generic kernel.
 *
 * Headers, in src/arch/<arch>/include/arch/:
 *   layout.h    the memory map (see kernel/mmu.h)
 *   cpu.h       arch_intr_enable/disable/enabled, arch_idle, arch_halt,
 *               arch_dma_barrier
 *   context.h   thread stacks and trap frames: running_thread, switch_to,
 *               arch_init_thread_stack, arch_init_user_frame,
 *               arch_return_to_user, arch_init_fork_child
 *   elf.h       ELF_CLASS and ELF_MACHINE of its programs
 * Functions:
 *   kernel/mmu.h        page tables
 *   kernel/interrupt.h  irq_register
 *   below               start-up
 * Boot: the arch's entry code sets up the direct map and the console
 * outputs, fills in boot_info and calls kernel_main().
 */

/* CPU tables, exception vectors and the interrupt controller. Runs first in
 * kernel_main, with interrupts off; it can't allocate memory. */
void arch_init(void);

/* The timer and the devices: console input, disks. Runs once threads exist
 * and interrupts are on (drivers may wait for their device's interrupt). */
void arch_init_devices(void);

#endif
