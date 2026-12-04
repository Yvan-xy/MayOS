/* The PC's first serial port (COM1, an 8250/16550 UART) as a console:
 * output (polled) and input (IRQ4). `make run` uses it as the terminal;
 * tests read the console from it. */
#include <system.h>
#include <arch/io.h>
#include <dev/tty.h>
#include <dev/console.h>
#include <dev/pc.h>
#include <kernel/interrupt.h>

#define COM1            0x3f8
#define REG_DATA        (COM1 + 0)  // DLAB=0: data, DLAB=1: divisor low byte
#define REG_IER         (COM1 + 1)  // DLAB=0: interrupt enable, DLAB=1: divisor high byte
#define REG_FCR         (COM1 + 2)  // FIFO control
#define REG_LCR         (COM1 + 3)  // line control
#define REG_MCR         (COM1 + 4)  // modem control
#define REG_LSR         (COM1 + 5)  // line status

#define COM1_IRQ        4

#define LCR_DLAB        0x80
#define LCR_8N1         0x03
#define LSR_DATA_READY  0x01
#define LSR_THR_EMPTY   0x20
#define IER_RX          0x01        // interrupt when a byte arrives
#define MCR_DTR_RTS     0x03
#define MCR_OUT2        0x08        // on a PC, gates the UART's interrupt line

static void uart_write(char c) {
    while (!(inportb(REG_LSR) & LSR_THR_EMPTY));
    outportb(REG_DATA, c);
}

// a terminal wants "\r\n" for a new line, and the console's backspace erases
static void uart_putc(char c) {
    if (c == '\n') {
        uart_write('\r');
    } else if (c == '\b') {
        uart_write('\b');
        uart_write(' ');
    }
    uart_write(c);
}

void uart8250_init(void) {
    outportb(REG_IER, 0x00);        // no interrupts: output is polled
    outportb(REG_LCR, LCR_DLAB);
    outportb(REG_DATA, 0x01);       // divisor 1 = 115200 baud
    outportb(REG_IER, 0x00);
    outportb(REG_LCR, LCR_8N1);
    outportb(REG_FCR, 0x07);        // enable and clear FIFOs, interrupt at 1 byte
    outportb(REG_MCR, MCR_DTR_RTS); // OUT2 clear: no interrupts yet
    console_register(uart_putc);
}

static void uart_irq(uint32_t irq UNUSED) {
    while (inportb(REG_LSR) & LSR_DATA_READY) {
        tty_input(inportb(REG_DATA));
    }
}

void uart8250_input_init(void) {
    while (inportb(REG_LSR) & LSR_DATA_READY) {    // typed during boot
        inportb(REG_DATA);
    }
    irq_register(COM1_IRQ, uart_irq);
    outportb(REG_MCR, MCR_DTR_RTS | MCR_OUT2);
    outportb(REG_IER, IER_RX);
}
