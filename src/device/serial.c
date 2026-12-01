#include <system.h>
#include <dev/serial.h>

#define COM1            0x3f8
#define REG_DATA        (COM1 + 0)  // DLAB=0: data, DLAB=1: divisor low byte
#define REG_IER         (COM1 + 1)  // DLAB=0: interrupt enable, DLAB=1: divisor high byte
#define REG_FCR         (COM1 + 2)  // FIFO control
#define REG_LCR         (COM1 + 3)  // line control
#define REG_MCR         (COM1 + 4)  // modem control
#define REG_LSR         (COM1 + 5)  // line status

#define LCR_DLAB        0x80
#define LCR_8N1         0x03
#define LSR_THR_EMPTY   0x20

static int serial_ready = 0;

void serial_init(void) {
    outportb(REG_IER, 0x00);        // no interrupts: output is polled
    outportb(REG_LCR, LCR_DLAB);
    outportb(REG_DATA, 0x01);       // divisor 1 = 115200 baud
    outportb(REG_IER, 0x00);
    outportb(REG_LCR, LCR_8N1);
    outportb(REG_FCR, 0xc7);        // enable and clear FIFOs
    outportb(REG_MCR, 0x03);        // DTR | RTS, OUT2 clear so IRQ4 stays quiet
    serial_ready = 1;
}

static void serial_write(char c) {
    while (!(inportb(REG_LSR) & LSR_THR_EMPTY));
    outportb(REG_DATA, c);
}

void serial_putc(char c) {
    if (!serial_ready) {
        return;
    }
    if (c == '\n') {
        serial_write('\r');
    }
    serial_write(c);
}
