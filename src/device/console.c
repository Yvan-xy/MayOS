#include <lib/sync.h>
#include <kernel/thread.h>
#include <dev/console.h>

#define MAX_OUTPUTS 4

static console_output* outputs[MAX_OUTPUTS];
static int output_count;
static lock console_lock;

void console_register(console_output* out) {
    if (output_count < MAX_OUTPUTS) {
        outputs[output_count++] = out;
    }
}

void putch(char c) {
    int i;
    for (i = 0; i < output_count; i++) {
        outputs[i](c);
    }
}

void puts(const char* str) {
    while (*str) {
        putch(*str++);
    }
}

void put_int(uint32_t num) {
    char buf[11];
    int i;
    buf[0] = '0';
    buf[1] = 'x';
    for (i = 0; i < 8; i++) {
        buf[2 + i] = "0123456789ABCDEF"[(num >> (28 - 4 * i)) & 0xf];
    }
    buf[10] = 0;
    puts(buf);
}

// clear the screen and put the cursor top left
void cls(void) {
    puts("\033[2J\033[H");
}

void console_init(void) {
    lock_init(&console_lock);
}

void console_acquire(void) {
    lock_acquire(&console_lock);
}

void console_release(void) {
    lock_release(&console_lock);
}

void console_put_str(const char* str) {
    console_acquire();
    puts(str);
    console_release();
}

/* Print exactly count bytes: buf needn't be NUL-terminated. */
void console_put_bytes(const char* buf, size_t count) {
    size_t i;
    console_acquire();
    for (i = 0; i < count; i++) {
        putch(buf[i]);
    }
    console_release();
}

void console_put_char(char ch) {
    console_acquire();
    putch(ch);
    console_release();
}

void console_put_int(uint32_t num) {
    console_acquire();
    put_int(num);
    console_release();
}
