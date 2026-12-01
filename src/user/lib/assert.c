#include <stdio.h>
#include <stdlib.h>
#include <assert.h>

void user_spin(const char* filename, int line, const char* func, const char* condition) {
    printf("\n!!!!! user assertion failed !!!!!\n"
           "filename: %s\nline: %d\nfunction: %s\ncondition: %s\n",
           filename, line, func, condition);
    exit(-1);
}
