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

int32_t tty_foreground(void) {
    INTR_STATUS old = close_intr();
    if (foreground != 0 && !signal_send_group(foreground, 0)) {
        foreground = 0;     // e.g. the shell that had it exited
    }
    int32_t pgid = foreground;
    set_intr_status(old);
    return pgid;
}

void tty_set_foreground(int32_t pgid) {
    foreground = pgid;
}

int32_t tty_check_reader(void) {
    struct task_struct* cur = running_thread();
    int32_t pgid = tty_foreground();
    if (pgid == 0 || cur->pgid == pgid) {
        return 0;
    }
    if (cur->parent_pid == INIT_PID || signal_ignored_or_blocked(cur, SIGTTIN)) {
        return -1;
    }
    signal_send_group(cur->pgid, SIGTTIN);
    return ERESTART;
}

/* The check is made again after every wait: the console may have gone to
 * another group meanwhile (e.g. a new shell took it from the one that
 * started this reader and was killed). */
int32_t tty_getchar(void) {
    INTR_STATUS old = close_intr();
    int32_t result;
    while ((result = tty_check_reader()) == 0 && count == 0) {
        if (!thread_wait(&readers, TASK_BLOCKED)) {
            result = ERESTART;
            break;
        }
    }
    if (result == 0) {
        result = (uint8_t)take();
    }
    set_intr_status(old);
    return result;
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
