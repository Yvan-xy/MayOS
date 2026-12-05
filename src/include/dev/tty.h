#ifndef MAY_DEV_TTY_H
#define MAY_DEV_TTY_H

/* Console input: input drivers (a keyboard, a serial port) feed characters
 * in from their interrupt handlers; read() on fd 0 takes them out.
 *
 * Characters are ASCII. Control keys arrive as ASCII control codes
 * (Ctrl-C = 3, Ctrl-L = 12, ...), the erase key as '\b' and Enter as '\n'.
 * Ctrl-D at the start of a read() of the console is the end of input. */

#include <stdbool.h>
#include <stdint.h>

#define TTY_CTRL(c) ((c) & 0x1f)

void tty_init(void);
void tty_input(char c);     // interrupts off; dropped if the buffer is full
int32_t tty_getchar(void);  // waits for one (0-255); ERESTART if a signal comes first
bool tty_poll(char* c);     // one if there is one, without waiting

#endif
