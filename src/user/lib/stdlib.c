/* Parts of the C library's stdlib.h (malloc is in malloc.c). */
#include <stdlib.h>

int atoi(const char* str) {
    int sign = 1, n = 0;
    while (*str == ' ') {
        str++;
    }
    if (*str == '-' || *str == '+') {
        sign = *str++ == '-' ? -1 : 1;
    }
    while (*str >= '0' && *str <= '9') {
        n = n * 10 + (*str++ - '0');
    }
    return sign * n;
}
