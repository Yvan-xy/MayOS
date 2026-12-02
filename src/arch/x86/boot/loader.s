%include "boot.s"

section loader vstart=LOADER_BASE_ADDR

GDT_BASE:
    dd  0x00000000
    dd  0x00000000

CODE_DESC:
    dd  0x0000FFFF
    dd  DESC_CODE_HIGH4

DATA_STACK_DESC:
    dd  0x0000FFFF
    dd  DESC_DATA_HIGH4

VEDIO_DESC:
    dd  0x80000007          ; limit=(0xbffff - 0xb8000)/4k = 0x7
    dd DESC_VIDEO_HIGH4

    GDT_SIZE    equ     $ - GDT_BASE
    GDT_LIMIT   equ     GDT_SIZE - 1
    times 60 dq 0           ; 60 descriptors

    
    SELECTOR_CODE   equ     (0x0001 << 3) + TI_GDT + RPL0
    SELECTOR_DATA   equ     (0x0002 << 3) + TI_GDT + RPL0
    SELECTOR_VIDEO  equ     (0x0003 << 3) + TI_GDT + RPL0

    ; struct loader_info (src/arch/x86/setup.c): the kernel gets its
    ; address in ebx and reads the machine's description from it.
    boot_info:
                    dd BOOT_INFO_MAGIC
    total_mem_bytes dd 0    ; size of memory
    disk_count      dd 0    ; hard disks the BIOS found

    gdt_ptr     dw GDT_LIMIT
                dd GDT_BASE

    ards_nr dw 0            ; ARDS number
    ; E820 entries (20 bytes each) fill the space up to loader_start, which
    ; must stay at offset 0x300: the MBR jumps there.
    ards_buf:
    times 0x300 - ($ - $$) db 0
    ARDS_MAX equ ($ - ards_buf) / 20

loader_start:
    mov sp, LOADER_BASE_ADDR
    mov bp, loadermsg
    mov cx, 17              ; msg length
    mov ax, 0x1301
    mov bx, 0x001f
    mov dx, 0x1800
    int 0x10


; --------------- Probe_memory ---------------
; int 15h eax = 0000E820h, edx = 534D4150h ('SMAP')
    xor ebx, ebx
    mov edx, 0x534d4150
    mov di, ards_buf

.e820_mem_get_loop:
    mov eax, 0x0000e820
    mov ecx, 20
    int 0x15
    jc .e820_failed_so_try_e801     ; if cf = 1, then there are some mistakes
    add di, cx                      ; update buffer pointer
    inc word [ards_nr]              ; recode numbers of ARDS
    cmp word [ards_nr], ARDS_MAX    ; buffer full: use the entries we have
    jae .e820_done
    cmp ebx, 0                      ; if ebx = 0 and cf != 1, then all ARDS have been returned
    jnz .e820_mem_get_loop
.e820_done:

    ; memory size = the highest end of a usable (type 1) region; reserved
    ; regions near 4 GB would overflow and aren't RAM
    mov cx, [ards_nr]
    mov ebx, ards_buf
    xor edx, edx
.find_max_mem_area:
    cmp dword [ebx+16], 1
    jne .next_ards
    mov eax, [ebx]
    add eax, [ebx+8]
    cmp edx, eax
    jae .next_ards
    mov edx, eax
.next_ards:
    add ebx, 20
    loop .find_max_mem_area
    jmp .mem_get_ok

.e820_failed_so_try_e801:
    mov ax, 0xe801
    int 0x15
    jc .e801_failed_so_try88

    mov cx, 0x400
    mul cx
    shl edx, 16
    and eax, 0x0000FFFF
    or edx, eax
    add edx, 0x100000
    mov esi, edx

    xor eax, eax
    mov ax, bx
    mov ecx, 0x100000
    mul ecx
    add esi, eax
    mov edx, esi
    jmp .mem_get_ok

.e801_failed_so_try88:
    mov ah, 0x88
    int 0x15
    jc .error_hlt
    and eax, 0x0000FFFF
    mov cx, 0x400
    mul cx
    shl edx, 16
    or edx, eax
    add edx, 0x100000

.mem_get_ok:
    mov [total_mem_bytes], edx

    ; the BIOS data area counts the hard disks
    movzx eax, byte [0x475]
    mov [disk_count], eax



; =========================== Start Protection Mode ===========================
; 0. disable interrupts: there is no IDT until the kernel installs one, and
;    the IDE drive raises IRQ14 while the kernel is being read
; 1. open A20
; 2. load gdt
; 3. set cr0[0] = 1
    cli

    ; Open A20 
    in al, 0x92
    or al, 0000_0010b
    out 0x92, al

    ; load gdt
    lgdt [gdt_ptr]

    ; set cr0[0] = 1
    mov eax, cr0
    or eax, 0x00000001
    mov cr0, eax

    jmp dword SELECTOR_CODE:p_mode_start

.error_hlt:                                   ; halt if error
    hlt

[bits 32]
p_mode_start:
    mov ax, SELECTOR_DATA
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov esp, LOADER_STACK_TOP
    mov ax, SELECTOR_VIDEO
    mov gs, ax

    mov byte [gs:160], 'P'
    
; ------- Load Kernel Bin --------
    mov eax, KERNEL_START_SECTOR              ; Sector of kernel bin
    mov ebx, KERNEL_ENTRY_POINT           ; Load kernel to 0xc0001500
    mov ecx, 200
    call rd_disk_m32

; ======= Enable Virtual Memory =======
    call setup_page                           ; set virtual page
    sgdt [gdt_ptr]                            ; save gdt_ptr

    mov ebx, [gdt_ptr + 2]
    or dword [ebx + 0x18 + 4], 0xc0000000
    add dword [gdt_ptr + 2], 0xc0000000
    add esp, 0xc0000000

    mov eax, PAGE_DIR_TABLE_POS
    mov cr3, eax

    mov eax, cr0
    or eax, 0x80000000
    mov cr0, eax

    lgdt [gdt_ptr]

    mov byte [gs:160] , 'V' 

    jmp SELECTOR_CODE:enter_kernel

    jmp $

enter_kernel:
    mov ebx, boot_info                        ; physical address of struct boot_info
    jmp KERNEL_ENTRY

; -------------- create PDT &PTE -------------
; Every mapping made here is the kernel's: supervisor-only (PG_US_S), so
; user code can't touch kernel memory or, through the last (recursive) PDE,
; the page tables.
setup_page:

; clear directory first
    mov ecx, 4096
    xor esi, esi
.clear_page_dir:
    mov byte [PAGE_DIR_TABLE_POS + esi], 0
    inc esi
    loop .clear_page_dir

; create (first & last) PDE
.create_pdt:
    mov eax,PAGE_DIR_TABLE_POS
    add eax,0x1000
    mov ebx,eax
    or eax, PG_US_S | PG_RW_W | PG_P
    mov [PAGE_DIR_TABLE_POS + 0x0], eax         ; first PDE
    mov [PAGE_DIR_TABLE_POS + 0xc00], eax       ; 0xc00 means 768th PDE, indicating 0xc0000000~ mem 
    sub eax, 0x1000
    mov [PAGE_DIR_TABLE_POS +  4092], eax       ; last PDE point to PDE start addr

; create PTE: the first 4 MB, which hold the kernel and its page tables
; (the kernel maps the rest of memory itself, see src/arch/x86/paging.c)
    mov ecx, 1024
    xor esi,esi
    mov edx, PG_US_S | PG_RW_W | PG_P
.create_pte:
    mov [ebx+esi*4],edx                         ; ebx:0x101000, write each PTE
    add edx,4096                                ; each PTE control 4K mem
    inc esi
    loop .create_pte

; create kernel's other PDE
    mov eax, PAGE_DIR_TABLE_POS
    add eax,0x2000  ; second PDE addr
    or eax,PG_US_S | PG_RW_W | PG_P
    mov ebx, PAGE_DIR_TABLE_POS
    mov ecx,254     ; 769~1022th PDE
    mov esi,769
.create_kernel_pde:
    mov [ebx+esi*4], eax
    inc esi
    add eax, 0x1000
    loop .create_kernel_pde
    ret 


;-------------------read disk in x86 mode---------------
; eax: LBA sector index
; ebx: target mem addr
; ecx: number of sector to read     ;only use cl
;-------------------------------------------------------
rd_disk_m32:

    mov esi,eax     ;backup
    mov di,cx

;set number of sectors to read
    mov dx,0x1f2
    mov al,cl
    out dx,al   

    mov eax,esi     ;cover eax

;set LBA index
    ;LBA 0~7 bit
    mov dx,0x1f3
    out dx,al
    ;LBA 8~15 bit
    mov cl,8
    shr eax,cl
    mov dx,0x1f4
    out dx,al
    ;LBA 16~32 bit
    shr eax,cl
    mov dx,0x1f5
    out dx,al

    shr eax,cl  ;LBA 24~27 bit 
    and al,0x0f
    or al,0xe0      ;7~4 : 1110b ,means LBA mode
    mov dx,0x1f6
    out dx,al

;set read command 0x20
    mov dx,0x1f7
    mov al,0x20
    out dx,al

; wait for DRQ before every sector, see the comment in mbr.s
.next_sector:
    mov dx,0x1f7
.not_ready:
    nop
    in al,dx
    and al,0x88     ; 4th bit 1:disk ready  ; 7th bit 1: disk busy
    cmp al,0x08
    jnz .not_ready

    mov ecx,256
    mov dx,0x1f0

.go_on_read:
    in ax,dx
    mov [ebx], ax
    add ebx,2
    loop .go_on_read

    dec di
    jnz .next_sector
    ret



loadermsg   db '2 loader in real.'


