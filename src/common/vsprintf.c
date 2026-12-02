/* printf-style formatting, built into both the kernel and the user library:
 * %d %x %c %s %p (no widths). printf itself is in the user library, printk
 * in the kernel. */
#include <stdio.h>
#include <string.h>

static char* itoa(int value, char *str, int radix) {
    char reverse[36];
    char *p = reverse;
    int sign = (value >= 0) ? 1 : 0;

    value = (value >= 0) ? value : -value;
    *p++ = '\0';
    while (value >= 0) {
        *p++ = "0123456789abcdef"[value%radix];
        value /= radix;
        if (value == 0) break;
    }

    if (!sign) {
        *p = '-';
    } else {
        p--;
    }

    while (p >= reverse) {
        *str++ = *p--;
    }

    return str;
}

static char* uitoa(uint32_t value, char *str, int radix) {
    char reverse[36];
    char *p = reverse;

    *p++ = '\0';
    do {    // do-while so that 0 prints as "0"
        *p++ = "0123456789abcdef"[value%radix];
        value /= radix;
    } while (value != 0);
    p--;

    while (p >= reverse) {
        *str++ = *p--;
    }

    return str;
}

/* "0x" followed by all the hex digits of a pointer (8 or 16) */
static char* uitoa_p(uintptr_t num, char *str) {
    int i, digits = sizeof(uintptr_t) * 2;
    *str++ = '0';
    *str++ = 'x';
    for (i = 0; i < digits; i++) {
        *str++ = "0123456789ABCDEF"[(num >> (4 * (digits - 1 - i))) & 0xf];
    }
    *str = '\0';
    return str;
}

void vsprintf(char *buf, const char *fmt, va_list args) {
    char *p;

    for (p = buf; *fmt; fmt++) {
        if (*fmt != '%') {
            *p++ = *fmt;
            continue;
        }
        fmt++;  // *fmt = '%'
        switch (*fmt) {
        case 'd':
            itoa(va_arg(args, int),p,10);
            p += strlen(p);
            break;
        case 'x':
            uitoa(va_arg(args, unsigned int),p,16);
            p += strlen(p);
            break;
        case 'c':
            *p++ = (char)va_arg(args, int);   // char is promoted to int
            break;
        case 's':
            *p = '\0';
            strcat(p, va_arg(args, char *));
            p += strlen(p);
            break;
        case 'p':
            uitoa_p((uintptr_t)va_arg(args, void*), p);
            p += strlen(p);
            break;
        default:
            break;
        }
    }
    *p = '\0';
}

uint32_t sprintf(char* buf, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vsprintf(buf, fmt, args);
    va_end(args);
    return strlen(buf);
}