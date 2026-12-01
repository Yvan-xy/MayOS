#ifndef MAY_DEBUG_H
#define MAY_DEBUG_H

void panic_spin(char* filename, int line,
                const char* func, const char* condition) __attribute__((noreturn));

#define PANIC(...)  panic_spin(__FILE__, __LINE__, __func__, __VA_ARGS__)

#ifdef NDEBUG
#define ASSERT(CONDITION) ((void)0)
#else
#define ASSERT(CONDITION)  \
    if(CONDITION) {}       \
    else {                 \
        PANIC(#CONDITION); \
    }
#endif

#endif