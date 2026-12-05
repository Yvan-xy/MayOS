#include <system.h>
#include <arch/io.h>
#include <lib/debug.h>
#include <lib/printk.h>
#include <arch/idt.h>
#include <arch/segment.h>
#include <dev/console.h>
#include <kernel/exit.h>
#include <kernel/thread.h>
#include <kernel/memory.h>
#include <kernel/interrupt.h>

/* This array is actually an array of function pointers. We use
*  this to handle custom IRQ handlers for a given IRQ */
static irq_handler_fn* irq_routines[16] = {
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
#define PF_ERR_WRITE   0x2      // the page fault's error code: a write

// the signal that kills a program for exception int_no
static int fault_signal(uint32_t int_no) {
    switch (int_no) {
    case 0:  case 4:  case 16: case 19: return SIGFPE;  // divide, overflow, x87, SIMD
    case 1:  case 3:                    return SIGTRAP;
    case 6:  case 7:                    return SIGILL;
    case 17:                            return SIGBUS;  // alignment check
    default:                            return SIGSEGV;
    }
}

/* All CPU exceptions end up here (interrupt gates, so IF is clear).
 *
 * An exception raised in ring 3 is the process's fault: report it and kill
 * the process by the matching signal (SIGSEGV, SIGILL, ...), like a
 * crashing program on any other OS. An exception in ring 0 is a kernel
 * bug: dump the state and halt.
 */
void fault_handler(struct regs *r) {
    struct task_struct* cur = running_thread();
    const char* what = r->int_no < 32 ? exception_messages[r->int_no] : "Unknown";
    uint32_t cr2 = 0;
    if (r->int_no == INT_PAGE_FAULT) {
        __asm__ __volatile__ ("mov %%cr2, %0" : "=r" (cr2));
    }

    if ((r->cs & 3) == 3 && cur->pgdir != NULL && r->int_no == INT_PAGE_FAULT) {
        /* Like a syscall: interrupts on (the pools' locks may block). */
        open_intr();
        bool handled = user_page_fault(cr2, r->err_code & PF_ERR_WRITE);
        close_intr();
        if (handled) {
            signal_deliver(r, false);
            return;     // iret retries the instruction
        }
    }

    if ((r->cs & 3) == 3 && cur->pgdir != NULL) {
        printk("\n[kernel] %s (pid %d) killed: %s at eip=0x%x, err=0x%x, cr2=0x%x\n",
               cur->name, cur->pid, what, r->eip, r->err_code, cr2);
        /* Exiting runs in process context like a syscall, interrupts on. */
        open_intr();
        exit_process(EXIT_SIGNALED(fault_signal(r->int_no)));
    }

    /* Kernel fault. Don't take the console lock: its holder may be what broke. */
    close_intr();
    char buf[160];
    snprintf(buf, sizeof(buf), "\n%s Exception. System Halted!\n", what);
    puts(buf);
    snprintf(buf, sizeof(buf), "  int=%d err=0x%x eip=0x%x cs=0x%x eflags=0x%x cr2=0x%x\n",
            r->int_no, r->err_code, r->eip, r->cs, r->eflags, cr2);
    puts(buf);
    snprintf(buf, sizeof(buf), "  eax=0x%x ebx=0x%x ecx=0x%x edx=0x%x esi=0x%x edi=0x%x ebp=0x%x\n",
            r->eax, r->ebx, r->ecx, r->edx, r->esi, r->edi, r->ebp);
    puts(buf);
    snprintf(buf, sizeof(buf), "  task=%s pid=%d\n", cur->name, cur->pid);
    puts(buf);
    arch_halt();
}



/* Install the handler, then unmask the line. */
void irq_register(uint32_t irq, irq_handler_fn* handler) {
    ASSERT(irq < 16);
    irq_routines[irq] = handler;
    INTR_STATUS old = close_intr();
    if (irq < 8) {
        outportb(0x21, inportb(0x21) & ~(1 << irq));
    } else {
        outportb(0xA1, inportb(0xA1) & ~(1 << (irq - 8)));
    }
    set_intr_status(old);
}

static void pic_init(void) {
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
static void irq_remap(void) {
    pic_init();             // Init the PIC

    outportb(0x21, 0x20);   // Master ICW2, set begin interrupt number 32
    outportb(0xA1, 0x28);   // Slave  ICW2, set begin interrupt number 40

    outportb(0x21, 0x04);   // Master ICW3, IR2 connect slave
    outportb(0xA1, 0x02);   // Slave  ICW3, connect to master IR2

    outportb(0x21, 0x01);   // Master ICW4, 8086 mode, normal EOI
    outportb(0xA1, 0x01);   // Slave  ICW4, 8086 mode, normal EOI

    /* Every line masked until a driver registers for it, except IR2,
     * where the slave is connected. */
    outportb(0x21, 0xfb);
    outportb(0xA1, 0xff);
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
    irq_handler_fn* handler;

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

    uint32_t idx = r->int_no - 32;
    handler = irq_routines[idx];
    if (handler) {
        handler(idx);
    }

    if ((r->cs & 3) == 3) {
        signal_deliver(r, false);   // e.g. Ctrl-C, or a signal sent while it was preempted
    }
}
