#ifndef MAY_KERNEL_SYSCALL_H
#define MAY_KERNEL_SYSCALL_H

/* Install the int 0x80 gate and fill the syscall table (kernel/syscall.c). */
void syscall_init(void);

#endif
