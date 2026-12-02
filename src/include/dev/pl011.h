#ifndef MAY_DEV_PL011_H
#define MAY_DEV_PL011_H

/* An ARM PL011 UART as the console (device/pl011.c). */

#include <stdint.h>

/* Console output; base is the registers' virtual address. Polled, so it
 * works from early boot. */
void pl011_init(volatile void* base);

/* Console input, from its interrupt. */
void pl011_input_init(uint32_t irq);

#endif
