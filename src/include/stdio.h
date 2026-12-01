#ifndef MAY_STDIO_H
#define MAY_STDIO_H
#include <stdint.h>
#include <stdarg.h>

void vsprintf(char *buf, const char *fmt, va_list args);
uint32_t printf(const char *fmt, ...);
uint32_t sprintf(char *buf, const char* fmt, ...);

#endif
