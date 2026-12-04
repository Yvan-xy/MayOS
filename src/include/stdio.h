#ifndef MAY_STDIO_H
#define MAY_STDIO_H
#include <stdint.h>
#include <stddef.h>
#include <stdarg.h>

/* Kernel side: formatting only (src/common/vsprintf.c). Print with printk.
 * Like C's: at most size bytes are written, the NUL included, and the
 * result is the length the whole output would have had. */
int vsnprintf(char* buf, size_t size, const char* fmt, va_list args);
int snprintf(char* buf, size_t size, const char* fmt, ...);

#endif
