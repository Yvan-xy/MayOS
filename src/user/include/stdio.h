#ifndef MAYOS_USER_STDIO_H
#define MAYOS_USER_STDIO_H

#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>

/* Formatting supports %d %x %c %s %p %%, without widths. Like C's, the
 * n versions write at most size bytes, the NUL included, and return the
 * length the whole output would have had. printf output is limited to
 * 1023 characters per call. */
int vsnprintf(char* buf, size_t size, const char* fmt, va_list args);
int snprintf(char* buf, size_t size, const char* fmt, ...);
uint32_t printf(const char* fmt, ...);
int32_t dprintf(int32_t fd, const char* fmt, ...);     // to fd, e.g. 2 (stderr) for errors
void putchar(char ch);

#endif
