/* printf-style formatting, built into both the kernel and the user library:
 * %d %x %c %s %p %% (no widths or lengths). It never writes past the end
 * of the buffer: output that doesn't fit is cut short. printf itself is in
 * the user library, printk in the kernel. */
#include <stdio.h>
#include <string.h>

struct out {
    char* buf;
    size_t size;    // of buf, the NUL included
    size_t len;     // characters produced so far, written or not
};

static void put(struct out* o, char c) {
    if (o->len + 1 < o->size) {
        o->buf[o->len] = c;
    }
    o->len++;
}

static void put_str(struct out* o, const char* s) {
    if (s == NULL) {
        s = "(null)";
    }
    while (*s) {
        put(o, *s++);
    }
}

static void put_uint(struct out* o, uintptr_t value, unsigned base, int min_digits) {
    char digits[2 * sizeof(uintptr_t) * 4];     // enough for any base >= 2
    int n = 0;
    do {    // do-while so that 0 prints as "0"
        digits[n++] = "0123456789abcdef"[value % base];
        value /= base;
    } while (value != 0 || n < min_digits);
    while (n > 0) {
        put(o, digits[--n]);
    }
}

int vsnprintf(char* buf, size_t size, const char* fmt, va_list args) {
    struct out o = {buf, size, 0};
    for (; *fmt; fmt++) {
        if (*fmt != '%') {
            put(&o, *fmt);
            continue;
        }
        switch (*++fmt) {
        case 'd': {
            int v = va_arg(args, int);
            unsigned int u = v;
            if (v < 0) {
                put(&o, '-');
                u = 0u - u;     // also right for the most negative int
            }
            put_uint(&o, u, 10, 1);
            break;
        }
        case 'x':
            put_uint(&o, va_arg(args, unsigned int), 16, 1);
            break;
        case 'c':
            put(&o, (char)va_arg(args, int));     // char is promoted to int
            break;
        case 's':
            put_str(&o, va_arg(args, const char*));
            break;
        case 'p':   // "0x" and all the digits of a pointer (8 or 16), upper case
            put(&o, '0');
            put(&o, 'x');
            {
                uintptr_t v = (uintptr_t)va_arg(args, void*);
                int i, digits = sizeof(uintptr_t) * 2;
                for (i = digits - 1; i >= 0; i--) {
                    put(&o, "0123456789ABCDEF"[(v >> (4 * i)) & 0xf]);
                }
            }
            break;
        case '%':
            put(&o, '%');
            break;
        case '\0':  // a '%' at the very end
            fmt--;
            break;
        default:    // unknown: drop it, like before
            break;
        }
    }
    if (size > 0) {
        buf[o.len < size ? o.len : size - 1] = '\0';
    }
    return o.len;
}

int snprintf(char* buf, size_t size, const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int len = vsnprintf(buf, size, fmt, args);
    va_end(args);
    return len;
}
