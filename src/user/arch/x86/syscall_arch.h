#ifndef MAYOS_USER_SYSCALL_ARCH_H
#define MAYOS_USER_SYSCALL_ARCH_H

/* i386: number in eax, arguments in ebx, ecx, edx, int $0x80, result in eax. */

#include <stdint.h>

static inline intptr_t __syscall3(intptr_t nr, intptr_t a0, intptr_t a1, intptr_t a2) {
    intptr_t ret;
    __asm__ __volatile__ ("int $0x80"
                          : "=a" (ret)
                          : "a" (nr), "b" (a0), "c" (a1), "d" (a2)
                          : "memory");
    return ret;
}

/* name: what a signal handler returns to. It calls sigreturn (number nr),
 * which doesn't return, without touching the stack: the kernel finds its
 * signal frame there. Written as a label inside a function so that the
 * number can be an operand. */
#define SIGRETURN_TRAMPOLINE(name, nr)                      \
    static void __attribute__((used)) name##_holder(void) { \
        __asm__ __volatile__ (".globl " #name "\n"          \
                              ".type " #name ", @function\n" \
                              #name ":\n\t"                  \
                              "movl $%c0, %%eax\n\t"         \
                              "int $0x80\n"                  \
                              : : "i" (nr));                \
    }

#endif
