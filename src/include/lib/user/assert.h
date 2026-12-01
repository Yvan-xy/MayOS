#ifndef MAY_LIB_USER_ASSERT_H
#define MAY_LIB_USER_ASSERT_H

/* User-space assertions. Unlike the kernel's PANIC/ASSERT (lib/debug.h),
 * these must not execute privileged instructions such as cli, so they print
 * through the write syscall and terminate the calling process.
 */
void user_spin(char* filename, int line, const char* func, const char* condition);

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

#endif
