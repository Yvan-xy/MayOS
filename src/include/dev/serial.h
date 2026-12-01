#ifndef MAY_SERIAL_H
#define MAY_SERIAL_H

/* COM1 output. Everything printed to the VGA console is mirrored here, so
 * QEMU can log it (-serial) and tests can read it.
 */
void serial_init(void);
void serial_putc(char c);

#endif
