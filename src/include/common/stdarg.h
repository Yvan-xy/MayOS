#ifndef MAY_STDARG_H
#define MAY_STDARG_H

/* Use the compiler's varargs: walking the stack from the last named
 * argument only works for the i386 calling convention (x86_64 passes
 * arguments in registers). */
typedef __builtin_va_list va_list;

#define va_start(ap, last)  __builtin_va_start(ap, last)
#define va_arg(ap, type)    __builtin_va_arg(ap, type)
#define va_end(ap)          __builtin_va_end(ap)
#define va_copy(dst, src)   __builtin_va_copy(dst, src)

#endif
