/* Kernel linker script.
 *
 * boot/loader.s copies build/kernel.bin (a flat image of this ELF, made with
 * objcopy) to physical 0x1500 and jumps to virtual 0xc0001500. start.o is
 * linked first, so __start is the first byte of .text.
 */
OUTPUT_FORMAT("elf32-i386")
OUTPUT_ARCH(i386)
ENTRY(__start)

KERNEL_VBASE = 0xc0001500;

SECTIONS {
    . = KERNEL_VBASE;

    .text : {
        *(.text .text.*)
    }

    .rodata : {
        *(.rodata .rodata.*)
    }

    .data : {
        *(.data .data.*)
    }

    /* Not part of kernel.bin: nothing zeroes it yet, see __bss_start/__bss_end. */
    .bss : {
        __bss_start = .;
        *(.bss .bss.* COMMON)
        __bss_end = .;
    }

    __kernel_end = .;

    /DISCARD/ : {
        *(.comment)
        *(.note .note.*)
        *(.eh_frame .eh_frame_hdr)
    }
}
