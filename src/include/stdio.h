#ifndef MAY_STDIO_H
#define MAY_STDIO_H
#include <stdint.h>
#include <stdarg.h>

/* Kernel side: formatting only (src/common/vsprintf.c). Print with printk. */
void vsprintf(char *buf, const char *fmt, va_list args);
uint32_t sprintf(char *buf, const char* fmt, ...);

#endif
