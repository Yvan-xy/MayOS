#include <dev/tty.h>
#include <dev/ioqueue.h>

static ioqueue tty_buf;

void tty_init(void) {
    ioqueue_init(&tty_buf);
}

void tty_input(char c) {
    if (c == 0x7f) {    // terminals send DEL for the backspace key
        c = '\b';
    }
    if (!is_full(&tty_buf)) {
        ioq_putchar(&tty_buf, c);
    }
}

char tty_getchar(void) {
    return ioq_getchar(&tty_buf);
}
