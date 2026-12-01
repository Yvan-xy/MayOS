#ifndef MAY_STDINT_H
#define MAY_STDINT_H

typedef signed char                int8_t;
typedef signed short int           int16_t;
typedef signed int                 int32_t;
typedef signed long long int       int64_t;

typedef unsigned char              uint8_t;
typedef unsigned short int         uint16_t;
typedef unsigned int               uint32_t;
typedef unsigned long long int     uint64_t;

/* Integers that can hold a pointer: 32 bits on i386, 64 on x86_64. Use them
 * (not uint32_t) whenever a pointer is turned into a number. */
typedef __INTPTR_TYPE__            intptr_t;
typedef __UINTPTR_TYPE__           uintptr_t;

#endif
