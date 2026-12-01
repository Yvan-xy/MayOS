[bits 32]
extern main
extern exit
section .text
global __start
__start:
    push ebx
    push ecx
    call main

    push eax
    call exit

; No executable stack needed (silences the linker warning).
section .note.GNU-stack noalloc noexec nowrite progbits
