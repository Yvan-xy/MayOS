#ifndef MAYOS_USER_SYSCALL_ARCH_H
#define MAYOS_USER_SYSCALL_ARCH_H

/* aarch64: number in x8, arguments in x0, x1, x2, svc #0, result in x0.
 * The kernel restores every other register. */

#include <stdint.h>

static inline intptr_t __syscall3(intptr_t nr, intptr_t a0, intptr_t a1, intptr_t a2) {
    register intptr_t x8 __asm__ ("x8") = nr;
    register intptr_t x0 __asm__ ("x0") = a0;
    register intptr_t x1 __asm__ ("x1") = a1;
    register intptr_t x2 __asm__ ("x2") = a2;
    __asm__ __volatile__ ("svc #0"
                          : "+r" (x0)
                          : "r" (x8), "r" (x1), "r" (x2)
                          : "memory");
    return x0;
}

/* name: what a signal handler returns to. It calls sigreturn (number nr),
 * which doesn't return, without touching the stack: the kernel finds its
 * signal frame at sp. Written as a label inside a function so that the
 * number can be an operand. */
#define SIGRETURN_TRAMPOLINE(name, nr)                      \
    static void __attribute__((used)) name##_holder(void) { \
        __asm__ __volatile__ (".globl " #name "\n"          \
                              ".type " #name ", %%function\n" \
                              #name ":\n\t"                  \
                              "mov x8, #%c0\n\t"             \
                              "svc #0\n"                     \
                              : : "i" (nr));                \
    }

#endif
