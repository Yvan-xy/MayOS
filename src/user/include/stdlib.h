#ifndef MAYOS_USER_STDLIB_H
#define MAYOS_USER_STDLIB_H

#include <stddef.h>
#include <stdint.h>

void* malloc(uint32_t size);
void free(void* ptr);
void exit(int32_t status) __attribute__((noreturn));

#endif
