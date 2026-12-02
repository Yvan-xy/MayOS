/* The ARM PL011 UART: console output (polled) and input (interrupts). It
 * talks to a terminal, so it turns "\n" into "\r\n" and erases on "\b". */
#include <system.h>
#include <dev/tty.h>
#include <dev/pl011.h>
#include <dev/console.h>
#include <kernel/interrupt.h>

#define UART_DR     0x00    // data
#define UART_FR     0x18    // flags
#define UART_LCRH   0x2c    // line control
#define UART_CR     0x30    // control
#define UART_IMSC   0x38    // interrupt mask
#define UART_ICR    0x44    // interrupt clear

#define FR_RXFE     (1 << 4)    // receive FIFO empty
#define FR_TXFF     (1 << 5)    // transmit FIFO full
#define LCRH_WLEN8  (3 << 5)
#define CR_UARTEN   (1 << 0)
#define CR_TXE      (1 << 8)
#define CR_RXE      (1 << 9)
#define INT_RX      (1 << 4)    // a character arrived
#define INT_RT      (1 << 6)    // receive timeout

static volatile uint32_t* uart;

static inline uint32_t reg_read(uint32_t off) {
    return uart[off / 4];
}

static inline void reg_write(uint32_t off, uint32_t val) {
    uart[off / 4] = val;
}

static void uart_write(char c) {
    while (reg_read(UART_FR) & FR_TXFF);
    reg_write(UART_DR, (uint8_t)c);
}

static void uart_putc(char c) {
    if (c == '\n') {
        uart_write('\r');
    } else if (c == '\b') {     // the console's backspace erases
        uart_write('\b');
        uart_write(' ');
    }
    uart_write(c);
}

void pl011_init(volatile void* base) {
    uart = base;
    reg_write(UART_CR, 0);
    reg_write(UART_LCRH, LCRH_WLEN8);   // 8N1, no FIFO: one interrupt per character
    reg_write(UART_IMSC, 0);
    reg_write(UART_ICR, 0x7ff);
    reg_write(UART_CR, CR_UARTEN | CR_TXE | CR_RXE);
    console_register(uart_putc);
}

static void uart_irq(uint32_t irq UNUSED) {
    /* Clear first: a character that arrives while we drain raises the
     * interrupt again instead of being lost with it. */
    reg_write(UART_ICR, INT_RX | INT_RT);
    while (!(reg_read(UART_FR) & FR_RXFE)) {
        tty_input(reg_read(UART_DR) & 0xff);
    }
}

void pl011_input_init(uint32_t irq) {
    irq_register(irq, uart_irq);
    reg_write(UART_IMSC, INT_RX | INT_RT);
}
