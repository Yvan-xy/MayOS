# i386 on a PC, booted by its own BIOS boot loader (see the top Makefile for
# what an arch.mk defines).

CC      := gcc
LD      := ld
AR      := ar
OBJCOPY := objcopy
STRIP   := strip
NASM    := nasm
QEMU    := qemu-system-i386

ARCH_CFLAGS        := -m32 -fno-pie
# The kernel leaves the x87/SSE registers to user programs (switch_to
# saves them).
ARCH_KERNEL_CFLAGS := -mgeneral-regs-only
# kernel.bin is a flat image: the ELF's segment permissions don't matter.
KERNEL_LDFLAGS     := -m elf_i386 --no-warn-rwx-segments
USER_LDFLAGS       := -m elf_i386

# start.s holds __start at the kernel's load address: it is linked first.
ARCH_KERNEL_ASM := $(ARCHDIR)/start.s
ARCH_DRIVERS    := vga uart8250 keyboard pit ide
CRT0_SRC        := $(SRC)/user/arch/x86/crt0.s

$(BUILD)/obj/kernel/%.o: $(SRC)/%.s
	@mkdir -p $(@D)
	$(NASM) -f elf -o $@ $<

$(CRT0): $(CRT0_SRC)
	@mkdir -p $(@D)
	$(NASM) -f elf -o $@ $<

# The boot disk (sda, 1 MB): MBR at sector 0, loader at sector 2, kernel
# (a flat binary) at sector 9. The loader and MBR read fixed sector counts.
BOOTDIR            := $(ARCHDIR)/boot
BOOT_IMG           := $(BUILD)/boot.img
BOOT_SECTORS       := 2048
KERNEL_MAX_SECTORS := 200
LOADER_MAX_SECTORS := 4

$(BUILD)/kernel.bin: $(BUILD)/kernel.elf
	$(OBJCOPY) -O binary $< $@
	@size=$$(stat -c %s $@); max=$$(( $(KERNEL_MAX_SECTORS) * 512 )); \
	if [ $$size -gt $$max ]; then \
	    echo "error: kernel.bin is $$size bytes but the loader only reads $$max"; \
	    rm -f $@; exit 1; \
	fi

$(BUILD)/%.bin: $(BOOTDIR)/%.s $(BOOTDIR)/include/boot.s
	@mkdir -p $(@D)
	$(NASM) -I$(BOOTDIR)/include/ -o $@ $<

$(BOOT_IMG): $(BUILD)/mbr.bin $(BUILD)/loader.bin $(BUILD)/kernel.bin
	@size=$$(stat -c %s $(BUILD)/loader.bin); max=$$(( $(LOADER_MAX_SECTORS) * 512 )); \
	if [ $$size -gt $$max ]; then \
	    echo "error: loader.bin is $$size bytes but the MBR only reads $$max"; exit 1; \
	fi
	rm -f $@.tmp
	dd if=/dev/zero          of=$@.tmp bs=512 count=0 seek=$(BOOT_SECTORS) status=none
	dd if=$(BUILD)/mbr.bin    of=$@.tmp bs=512 conv=notrunc status=none
	dd if=$(BUILD)/loader.bin of=$@.tmp bs=512 seek=2 conv=notrunc status=none
	dd if=$(BUILD)/kernel.bin of=$@.tmp bs=512 seek=9 conv=notrunc status=none
	mv $@.tmp $@

# sda is never written by the kernel, so it is opened with snapshot=on
# (read-only base file): several QEMUs can share it, e.g. `make run` and
# `make test` at the same time. Each needs its own filesystem disk (sdb).
QEMU_FLAGS = -M pc -m 32 -no-reboot \
             -drive file=$(BOOT_IMG),format=raw,if=ide,index=0,media=disk,snapshot=on \
             -drive file=$(1),format=raw,if=ide,index=1,media=disk

# The console is COM1, in the terminal, like on aarch64: Ctrl-A, then a
# lowercase x quits (not X or Ctrl-X); Ctrl-A, then c switches to the QEMU
# monitor.
QEMU_RUN_FLAGS := -nographic

# The VGA screen instead, drawn in the terminal with the keyboard as input.
# QEMU's monitor is Alt-2: Esc and 2 must reach QEMU together (pressed one
# after the other, QEMU usually sees two keys), then type "quit". Console
# output is also logged to serial.log.
.PHONY: run-vga
run-vga: all
	$(QEMU) $(call QEMU_FLAGS,$(FS_IMG)) -display curses -serial file:$(BUILD)/serial.log $(QEMU_EXTRA)

# Tests type through the QEMU monitor, so keys reach the PS/2 driver.
TEST_INPUT := monitor
