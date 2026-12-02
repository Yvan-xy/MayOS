#ifndef MAY_CONSOLE_H
#define MAY_CONSOLE_H

/* The kernel console: a stream of bytes, with ANSI escape sequences for
 * colours and clearing, written to every registered output (a VGA screen, a
 * serial port, ...). Outputs register during boot, before kernel_main. */

#include <stdint.h>
#include <stddef.h>

typedef void console_output(char c);
void console_register(console_output* out);

/* Unlocked: for early boot and panics. */
void putch(char c);
void puts(const char* str);
void put_int(uint32_t num);     // as 0x%08x
void cls(void);

/* Locked: everything else (printk, write to stdout). */
void console_init(void);
void console_acquire(void);
void console_release(void);
void console_put_str(const char* str);
void console_put_bytes(const char* buf, size_t count);
void console_put_char(char ch);
void console_put_int(uint32_t num);

/* ANSI colours for the kernel's own messages. */
#define ANSI_RESET  "\033[0m"
#define ANSI_BLUE   "\033[94m"
#define ANSI_CYAN   "\033[36m"

#endif
