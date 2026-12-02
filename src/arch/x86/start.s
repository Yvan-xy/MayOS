; This is the kernel's entry point.
[BITS 32]
global __start

KSTACK_SIZE equ 8192        ; arch/layout.h

__start:
    ; .bss isn't part of kernel.bin: zero it before any C code runs (this
    ; uses no stack, so the loader's will do).
    extern __bss_start, __bss_end
    mov edi, __bss_start
    mov ecx, __bss_end
    sub ecx, edi
    xor eax, eax
    cld
    rep stosb

    mov esp, boot_stack + KSTACK_SIZE   ; the main thread's stack

    jmp stublet


	
    ; EXTERN code, bss, end
    
    ; ; AOUT kludge - must be physical addresses. Make a note of these:
    ; ; The linker script fills in the data for these ones!
    ; dd code
    ; dd bss
    ; dd end
    dd __start


stublet:
    extern x86_main
    push ebx            ; the loader's struct loader_info (physical address)
    call x86_main
    jmp $

; Loads the IDT defined in '_idtp' into the processor.
; This is declared in C as 'extern void idt_load();'
global idt_load
extern idtp
idt_load:
    lidt [idtp]
    ret


;--- Set Interrupt service routine ---
; Every stub leaves the same frame (struct regs): the CPU pushes an error
; code for some exceptions, the others push a dummy 0 to keep the layout.
%macro m_isr 1
[global isr%1]
isr%1:
    push 0
    push %1
    jmp isr_common_stub
%endmacro

%macro m_isr_errcode 1
[global isr%1]
isr%1:
    push %1
    jmp isr_common_stub
%endmacro

%assign i 0
%rep 32
%if i == 8 || (i >= 10 && i <= 14) || i == 17 || i == 21 || i == 29 || i == 30
    m_isr_errcode i
%else
    m_isr i
%endif
%assign i i+1
%endrep



; We call a C function in here. We need to let the assembler know
; that 'fault_handler' exists in another file
extern fault_handler

; This is our common ISR stub. It saves the processor state, sets
; up for kernel mode segments, calls the C-level fault handler,
; and finally restores the stack frame.
isr_common_stub:
    pusha
    push ds
    push es
    push fs
    push gs

    mov ax, 0x10   ; kernel data selector
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax

    mov eax, esp
    push eax
    mov eax, fault_handler
    call eax
    
    pop eax
    pop gs
    pop fs
    pop es
    pop ds
    popa
    add esp, 8
    iret


; ---- Set Interrupt request ----
%macro m_irq 1
[global irq%1]
irq%1:
    push 0
    push %1+32
    jmp irq_common_stub
%endmacro

%assign i 0
%rep 16 
    m_irq i   
%assign i i+1
%endrep



extern irq_handler

; EOI is sent by irq_handler (kernel/interrupt.c) before the C handler runs.
irq_common_stub:
    pusha
    push ds
    push es
    push fs
    push gs

    mov ax,0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov eax, esp

    push eax
    mov eax, irq_handler
    call eax
    pop eax

global intr_exit
intr_exit:   
    pop gs
    pop fs
    pop es
    pop ds
    popa
    add esp, 8
    iret


extern syscall_dispatch
global _syscall
_syscall:
    push 0
    push 0x80
    jmp syscall_stub

syscall_stub:
    pusha
    push ds
    push es
    push fs
    push gs

    ; syscall_dispatch(eax, ebx, ecx, edx)
    push edx
    push ecx
    push ebx
    push eax

    ; user mode may have loaded anything (even null) into ds/es: use the
    ; kernel's (ebx is free, its value was pushed as an argument)
    mov bx, 0x10
    mov ds, bx
    mov es, bx
    mov fs, bx
    mov gs, bx

    call syscall_dispatch
    add esp, 16
    mov [esp + 11*4], eax           ; the frame's eax: gs,fs,es,ds,edi,esi,ebp,esp,ebx,edx,ecx,eax
    jmp intr_exit


; void switch_to(struct task_struct* cur, struct task_struct* next)
; Push the callee-saved registers (struct thread_stack, context.c), then
; save the x87/SSE state, which belongs to user programs (the kernel
; doesn't use it), in a 16-byte aligned struct fx_area below them that
; points back at them. cur->self_kstack (offset 0) gets the fx_area.
FX_AREA_SIZE equ 528            ; 512 for fxsave, then the pointer back

global switch_to
switch_to:
    push esi
    push edi
    push ebx
    push ebp
    mov edx, esp
    sub esp, FX_AREA_SIZE
    and esp, 0xfffffff0
    fxsave [esp]
    mov [esp + 512], edx

    mov eax, [edx + 20]         ; cur
    mov [eax], esp
    mov eax, [edx + 24]         ; next
    mov esp, [eax]

    fxrstor [esp]
    mov esp, [esp + 512]
    pop ebp
    pop ebx
    pop edi
    pop esi
    ret




; The main thread's PCB and stack: aligned like every other thread's, so
; running_thread() finds it from esp.
section .bss nobits alloc noexec write align=8192
global boot_stack
boot_stack:
    resb KSTACK_SIZE

; No executable stack needed (silences the linker warning).
section .note.GNU-stack noalloc noexec nowrite progbits
