/* Console input: what the input drivers' interrupt handlers type, until
 * console reads take it. */
#include <system.h>
#include <dev/tty.h>
#include <lib/list.h>
#include <kernel/signal.h>
#include <kernel/thread.h>
#include <kernel/interrupt.h>

#define TTY_BUF_SIZE 256

static char buf[TTY_BUF_SIZE];
static uint32_t head, tail, count;  // where the next char goes, comes from; how many
static list readers;                // waiting for input
static int32_t foreground;          // the process group keys signal; 0: none

void tty_init(void) {
    list_init(&readers);
}

void tty_input(char c) {
    if (c == 0x7f) {    // terminals send DEL for the backspace key
        c = '\b';
    } else if (c == '\r') {    // ... and CR for Enter: programs read lines ending in \n
        c = '\n';
    }
    int sig = c == TTY_CTRL('c') ? SIGINT
            : c == TTY_CTRL('z') ? SIGTSTP
            : c == TTY_CTRL('\\') ? SIGQUIT : 0;
    if (sig != 0 && foreground != 0 && signal_send_group(foreground, sig)) {
        head = tail = count = 0;    // what was typed ahead goes too
        return;
    }
    if (count == TTY_BUF_SIZE) {
        return;     // dropped
    }
    buf[head] = c;
    head = (head + 1) % TTY_BUF_SIZE;
    count++;
    thread_wake_all(&readers);
}

// one char, interrupts off
static char take(void) {
    char c = buf[tail];
    tail = (tail + 1) % TTY_BUF_SIZE;
    count--;
    return c;
}

int32_t tty_getchar(void) {
    INTR_STATUS old = close_intr();
    while (count == 0) {
        if (!thread_wait(&readers, TASK_BLOCKED)) {
            set_intr_status(old);
            return ERESTART;
        }
    }
    char c = take();
    set_intr_status(old);
    return (uint8_t)c;
}

void tty_set_foreground(int32_t pgid) {
    foreground = pgid;
}

int32_t tty_foreground(void) {
    return foreground;
}

bool tty_poll(char* c) {
    INTR_STATUS old = close_intr();     // nothing can take it in between
    bool any = count > 0;
    if (any) {
        *c = take();
    }
    set_intr_status(old);
    return any;
}
