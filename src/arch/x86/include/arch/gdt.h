#ifndef MAY_ARCH_GDT_H
#define MAY_ARCH_GDT_H
#include <kernel/thread.h>

/* GDT and TSS (kernel/tss.c). */

void update_tss_esp(struct task_struct* pthread);
void gdt_init(void);
#endif