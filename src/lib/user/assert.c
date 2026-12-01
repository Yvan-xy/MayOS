#include <stdio.h>
#include <lib/user/assert.h>
#include <lib/user/syscall.h>

void user_spin(char* filename, int line, const char* func, const char* condition) {
    printf("\n!!!!! user assertion failed !!!!!\n"
           "filename: %s\nline: %d\nfunction: %s\ncondition: %s\n",
           filename, line, func, condition);
    exit(-1);
    while (1);
}
