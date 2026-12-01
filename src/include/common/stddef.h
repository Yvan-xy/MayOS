#ifndef MAY_STDDEF_H
#define MAY_STDDEF_H

/* Freestanding definitions; the compiler's predefined types keep them right
 * on both i386 and x86_64. */

typedef __SIZE_TYPE__    size_t;
typedef __PTRDIFF_TYPE__ ptrdiff_t;

#define NULL ((void*)0)

#define offsetof(type, member) __builtin_offsetof(type, member)

#endif
