/* String and memory functions, built into both the kernel and the user
 * library (see include/common/string.h). Like the C library's, they don't
 * check for NULL. */
#include <string.h>

void* memcpy(void* dest, const void* src, size_t count) {
    const char* sp = src;
    char* dp = dest;
    while (count--) {
        *dp++ = *sp++;
    }
    return dest;
}

void* memset(void* dest, int val, size_t count) {
    unsigned char* p = dest;
    while (count--) {
        *p++ = (unsigned char)val;
    }
    return dest;
}

uint16_t* memsetw(uint16_t* dest, uint16_t val, size_t count) {
    uint16_t* p = dest;
    while (count--) {
        *p++ = val;
    }
    return dest;
}

int memcmp(const void* a, const void* b, size_t size) {
    const unsigned char* p = a;
    const unsigned char* q = b;
    for (; size > 0; size--, p++, q++) {
        if (*p != *q) {
            return *p < *q ? -1 : 1;
        }
    }
    return 0;
}

size_t strlen(const char* str) {
    size_t len = 0;
    while (str[len]) {
        len++;
    }
    return len;
}

char* strcpy(char* dest, const char* src) {
    char* d = dest;
    while ((*d++ = *src++));
    return dest;
}

char* strcat(char* dest, const char* src) {
    strcpy(dest + strlen(dest), src);
    return dest;
}

int strcmp(const char* a, const char* b) {
    while (*a != 0 && *a == *b) {
        a++;
        b++;
    }
    return (unsigned char)*a < (unsigned char)*b ? -1 : (unsigned char)*a > (unsigned char)*b;
}

char* strchr(const char* str, int ch) {
    for (; *str; str++) {
        if (*str == (char)ch) {
            return (char*)str;
        }
    }
    return NULL;
}

char* strrchr(const char* str, int ch) {
    const char* last = NULL;
    for (; *str; str++) {
        if (*str == (char)ch) {
            last = str;
        }
    }
    return (char*)last;
}

uint32_t strchrs(const char* str, int ch) {
    uint32_t n = 0;
    for (; *str; str++) {
        if (*str == (char)ch) {
            n++;
        }
    }
    return n;
}
