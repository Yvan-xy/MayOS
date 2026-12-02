#ifndef MAY_DEV_TTY_H
#define MAY_DEV_TTY_H

/* Console input: input drivers (a keyboard, a serial port) feed characters
 * in from their interrupt handlers; read() on fd 0 takes them out.
 *
 * Characters are ASCII. Control keys arrive as ASCII control codes
 * (Ctrl-C = 3, Ctrl-L = 12, ...), the erase key as '\b' and Enter as '\r'. */

#define TTY_CTRL(c) ((c) & 0x1f)

void tty_init(void);
void tty_input(char c);     // interrupts off; dropped if the buffer is full
char tty_getchar(void);     // blocks until there is one

#endif
