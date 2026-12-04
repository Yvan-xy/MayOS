#ifndef MAY_DEV_PC_H
#define MAY_DEV_PC_H

/* Drivers for PC hardware (src/device/), started by arch/x86. */

#include <stdint.h>

void vga_init(void);        // text-mode screen: a console output
void uart8250_init(void);   // COM1: a console output
void uart8250_input_init(void);     // ... and console input
void keyboard_init(void);   // PS/2 keyboard: console input
void pit_init(void);        // the 8253 timer, interrupting HZ times a second

#endif
