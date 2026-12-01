#ifndef MAY_STRING_H
#define MAY_STRING_H

/* String and memory functions, src/common/string.c: built into both the
 * kernel and the user library. */

#include <stddef.h>
#include <stdint.h>

void* memcpy(void* dest, const void* src, size_t count);
void* memset(void* dest, int val, size_t count);
uint16_t* memsetw(uint16_t* dest, uint16_t val, size_t count);
int memcmp(const void* a, const void* b, size_t size);

size_t strlen(const char* str);
char* strcpy(char* dest, const char* src);
char* strcat(char* dest, const char* src);
int strcmp(const char* a, const char* b);
char* strchr(const char* str, int ch);
char* strrchr(const char* str, int ch);
uint32_t strchrs(const char* str, int ch);     // count of ch in str

#endif
