#ifndef MAYOS_USER_STDIO_H
#define MAYOS_USER_STDIO_H

#include <stdint.h>
#include <stdarg.h>

/* Formatting supports %d %x %c %s %p, without widths. printf output is
 * limited to 1023 characters per call. */
void vsprintf(char* buf, const char* fmt, va_list args);
uint32_t sprintf(char* buf, const char* fmt, ...);
uint32_t printf(const char* fmt, ...);
void putchar(char ch);

#endif
