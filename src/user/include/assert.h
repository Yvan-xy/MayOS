#ifndef MAYOS_USER_ASSERT_H
#define MAYOS_USER_ASSERT_H

/* Print the failed condition and exit(-1). */
void user_spin(const char* filename, int line, const char* func, const char* condition)
    __attribute__((noreturn));

#define panic(...) user_spin(__FILE__, __LINE__, __func__, __VA_ARGS__)

#ifdef NDEBUG
#define ASSERT(CONDITION) ((void)0)
#else
#define ASSERT(CONDITION)      \
    if (CONDITION) {           \
    } else {                   \
        panic(#CONDITION);     \
    }
#endif
#define assert(CONDITION) ASSERT(CONDITION)

#endif
