#include <stdio.h>
#include <lib/printk.h>
#include <kernel/idt.h>
#include <kernel/exit.h>
#include <kernel/thread.h>
#include <kernel/interrupt.h>

/* This array is actually an array of function pointers. We use
*  this to handle custom IRQ handlers for a given IRQ */
static void *irq_routines[16] = {
    0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0
};

/* This is a simple string array. It contains the message that
*  corresponds to each and every exception. We get the correct
*  message by accessing like:
*  exception_message[interrupt_number] */
char *exception_messages[] = {
    "Division By Zero",
    "Debug",
    "Non Maskable Interrupt",
    "Breakpoint",
    "Into Detected Overflow",
    "Out of Bounds",
    "Invalid Opcode",
    "No Coprocessor",

    "Double Fault",
    "Coprocessor Segment Overrun",
    "Bad TSS",
    "Segment Not Present",
    "Stack Fault",
    "General Protection Fault",
    "Page Fault",
    "Unknown Interrupt",

    "Coprocessor Fault",
    "Alignment Check",
    "Machine Check",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",

    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved",
    "Reserved"
};

#define INT_PAGE_FAULT 14

/* All CPU exceptions end up here (interrupt gates, so IF is clear).
 *
 * An exception raised in ring 3 is the process's fault: report it and kill
 * the process with exit status -1, like a crashing program on any other OS.
 * An exception in ring 0 is a kernel bug: dump the state and halt.
 */
void fault_handler(struct regs *r) {
    struct task_struct* cur = running_thread();
    const char* what = r->int_no < 32 ? exception_messages[r->int_no] : "Unknown";
    uint32_t cr2 = 0;
    if (r->int_no == INT_PAGE_FAULT) {
        __asm__ __volatile__ ("mov %%cr2, %0" : "=r" (cr2));
    }

    if ((r->cs & 3) == 3 && cur->pgdir != NULL) {
        printk("\n[kernel] %s (pid %d) killed: %s at eip=0x%x, err=0x%x, cr2=0x%x\n",
               cur->name, cur->pid, what, r->eip, r->err_code, cr2);
        /* sys_exit runs in process context like a syscall, interrupts on. */
        open_intr();
        sys_exit(-1);
        return;     // not reached: sys_exit never returns to a dying process
    }

    /* Kernel fault. Don't take the console lock: its holder may be what broke. */
    close_intr();
    char buf[160];
    sprintf(buf, "\n%s Exception. System Halted!\n", what);
    puts(buf);
    sprintf(buf, "  int=%d err=0x%x eip=0x%x cs=0x%x eflags=0x%x cr2=0x%x\n",
            r->int_no, r->err_code, r->eip, r->cs, r->eflags, cr2);
    puts(buf);
    sprintf(buf, "  eax=0x%x ebx=0x%x ecx=0x%x edx=0x%x esi=0x%x edi=0x%x ebp=0x%x\n",
            r->eax, r->ebx, r->ecx, r->edx, r->esi, r->edi, r->ebp);
    puts(buf);
    sprintf(buf, "  task=%s pid=%d\n", cur->name, cur->pid);
    puts(buf);
    for (;;) {
        __asm__ __volatile__ ("cli; hlt");
    }
}



/* This installs a custom IRQ handler for the given IRQ */
void irq_install_handler(int irq, void (*handler)(struct regs *r)) {
    irq_routines[irq] = handler;
}

/* This clears the handler for a given IRQ */
void irq_uninstall_handler(int irq) {
    irq_routines[irq] = 0;
}

void pic_init(void) {
    outportb(0x20, 0x11);   // Master ICW1, cascade
    outportb(0xA0, 0x11);   // Slave  ICW1  cascade
}

/* Normally, IRQs 0 to 7 are mapped to entries 8 to 15. This
*  is a problem in protected mode, because IDT entry 8 is a
*  Double Fault! Without remapping, every time IRQ0 fires,
*  you get a Double Fault Exception, which is NOT actually
*  what's happening. We send commands to the Programmable
*  Interrupt Controller (PICs - also called the 8259's) in
*  order to make IRQ0 to 15 be remapped to IDT entries 32 to
*  47 */
void irq_remap(void) {
    pic_init();             // Init the PIC

    outportb(0x21, 0x20);   // Master ICW2, set begin interrupt number 32
    outportb(0xA1, 0x28);   // Slave  ICW2, set begin interrupt number 40

    outportb(0x21, 0x04);   // Master ICW3, IR2 connect slave
    outportb(0xA1, 0x02);   // Slave  ICW3, connect to master IR2

    outportb(0x21, 0x01);   // Master ICW4, 8086 mode, normal EOI
    outportb(0xA1, 0x01);   // Slave  ICW4, 8086 mode, normal EOI

    /* Open all IR */
    // outportb(0x21, 0xfe);
    // outportb(0xA1, 0xff);
    outportb(0x21, 0x0);
    outportb(0xA1, 0x0);
}

/* We first remap the interrupt controllers, and then we install
*  the appropriate ISRs to the correct entries in the IDT. This
*  is just like installing the exception handlers */
void irq_install() {
    irq_remap();

    idt_set_gate(32, (unsigned)irq0,  SELECTOR_K_CODE, 0x8E);
    idt_set_gate(33, (unsigned)irq1,  SELECTOR_K_CODE, 0x8E);
    idt_set_gate(34, (unsigned)irq2,  SELECTOR_K_CODE, 0x8E);
    idt_set_gate(35, (unsigned)irq3,  SELECTOR_K_CODE, 0x8E);
    idt_set_gate(36, (unsigned)irq4,  SELECTOR_K_CODE, 0x8E);
    idt_set_gate(37, (unsigned)irq5,  SELECTOR_K_CODE, 0x8E);
    idt_set_gate(38, (unsigned)irq6,  SELECTOR_K_CODE, 0x8E);
    idt_set_gate(39, (unsigned)irq7,  SELECTOR_K_CODE, 0x8E);

    idt_set_gate(40, (unsigned)irq8,  SELECTOR_K_CODE, 0x8E);
    idt_set_gate(41, (unsigned)irq9,  SELECTOR_K_CODE, 0x8E);
    idt_set_gate(42, (unsigned)irq10, SELECTOR_K_CODE, 0x8E);
    idt_set_gate(43, (unsigned)irq11, SELECTOR_K_CODE, 0x8E);
    idt_set_gate(44, (unsigned)irq12, SELECTOR_K_CODE, 0x8E);
    idt_set_gate(45, (unsigned)irq13, SELECTOR_K_CODE, 0x8E);
    idt_set_gate(46, (unsigned)irq14, SELECTOR_K_CODE, 0x8E);
    idt_set_gate(47, (unsigned)irq15, SELECTOR_K_CODE, 0x8E);
}


void irq_handler(struct regs *r) {
    /* This is a blank function pointer */
    void (*handler)(struct regs *r);

    /* Find out if we have a custom handler to run for this
    *  IRQ, and then finally, run it */

    /*
    if (r->int_no != 0x20) {
        LOG("int_no is: ", r->int_no);
    }
    */

    /* Acknowledge the PIC first. The timer handler may switch to another
    *  thread and not come back here for a long time; IF stays clear until
    *  we return (interrupt gate), so the early EOI can't nest this IRQ.
    *  IRQ8 - 15 come through the slave controller, which needs its own EOI. */
    if (r->int_no >= 40) {
        outportb(0xA0, 0x20);
    }
    outportb(0x20, 0x20);

    int idx = r->int_no - 32;
    handler = irq_routines[idx];
    if (handler) {
        handler(r);
    }
}

/* Open interrupt flag. Return old status. */
INTR_STATUS open_intr() {
    INTR_STATUS old_status;
    old_status = get_intr_status();
    if (old_status == INTR_OFF) {
        __asm__ __volatile__ ("sti");
    }
    return old_status;
}

/* Close interrupt flag. Return old status. */
INTR_STATUS close_intr() {
    INTR_STATUS old_status;
    old_status = get_intr_status();
    if (get_intr_status() == INTR_ON) {
        __asm__ __volatile__ ("cli" : : : "memory");
    }
    return old_status;
}

/* Set interrupt flag, return old status. */
INTR_STATUS set_intr_status(INTR_STATUS status) {
    return (status & INTR_ON) ? open_intr() : close_intr();
}

/* Get current interrupt status. */
INTR_STATUS get_intr_status() {
    uint32_t eflages = 0;
    GET_EFALGS(eflages);
    return (EFLAG_IF & eflages) ? INTR_ON : INTR_OFF;
};