#include <dev/tty.h>
#include <dev/ioqueue.h>
#include <kernel/interrupt.h>

static ioqueue tty_buf;

void tty_init(void) {
    ioqueue_init(&tty_buf);
}

void tty_input(char c) {
    if (c == 0x7f) {    // terminals send DEL for the backspace key
        c = '\b';
    } else if (c == '\r') {    // ... and CR for Enter: programs read lines ending in \n
        c = '\n';
    }
    if (!is_full(&tty_buf)) {
        ioq_putchar(&tty_buf, c);
    }
}

char tty_getchar(void) {
    return ioq_getchar(&tty_buf);
}

bool tty_poll(char* c) {
    INTR_STATUS old = close_intr();     // nothing can take it in between
    bool any = !is_empty(&tty_buf);
    if (any) {
        *c = ioq_getchar(&tty_buf);
    }
    set_intr_status(old);
    return any;
}
