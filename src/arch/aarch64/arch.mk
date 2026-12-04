# aarch64 on QEMU's "virt" machine: the UEFI firmware (edk2) boots Limine
# from an EFI system partition, and Limine loads the kernel ELF (see the
# top Makefile for what an arch.mk defines).

CROSS   := aarch64-linux-gnu-
CC      := $(CROSS)gcc
LD      := $(CROSS)ld
AR      := $(CROSS)ar
OBJCOPY := $(CROSS)objcopy
STRIP   := $(CROSS)strip
QEMU    := qemu-system-aarch64

# Programs may use FP/SIMD: switch_to saves those registers. The kernel
# doesn't use them, so they still hold the program's values while it runs
# a syscall or an interrupt. No libgcc helpers for atomics.
ARCH_CFLAGS        := -mno-outline-atomics -fno-pie
ARCH_KERNEL_CFLAGS := -mgeneral-regs-only
KERNEL_LDFLAGS     := -z max-page-size=4096
USER_LDFLAGS       := -z max-page-size=4096

ARCH_KERNEL_ASM := $(ARCHDIR)/entry.S
ARCH_DRIVERS    := pl011 virtio_blk
CRT0_SRC        := $(SRC)/user/arch/aarch64/crt0.S

$(BUILD)/obj/kernel/%.o: $(SRC)/%.S
	@mkdir -p $(@D)
	$(CC) $(KERNEL_CFLAGS) -c -o $@ $<

$(CRT0): $(CRT0_SRC)
	@mkdir -p $(@D)
	$(CC) $(USER_CFLAGS) -c -o $@ $<

# The boot disk: an EFI system partition (FAT, no partition table) with
# Limine and its configuration in /EFI/BOOT, and the kernel in /boot.
LIMINE_DIR := /opt/limine
FIRMWARE   := /usr/share/qemu-efi-aarch64/QEMU_EFI.fd
BOOT_IMG   := $(BUILD)/esp.img

$(BOOT_IMG): $(BUILD)/kernel.elf $(ARCHDIR)/limine.conf
	rm -f $@.tmp
	dd if=/dev/zero of=$@.tmp bs=1M count=16 status=none
	mformat -i $@.tmp -v MAYOS ::
	mmd -i $@.tmp ::/EFI ::/EFI/BOOT ::/boot
	mcopy -i $@.tmp $(LIMINE_DIR)/BOOTAA64.EFI ::/EFI/BOOT/
	mcopy -i $@.tmp $(ARCHDIR)/limine.conf ::/EFI/BOOT/
	mcopy -i $@.tmp $(BUILD)/kernel.elf ::/boot/mayos.elf
	mv $@.tmp $@

# The firmware boots from the ESP on virtio-blk-pci; the kernel only drives
# virtio-mmio, where the filesystem disk is (vda). Both disks are virtio
# 1.0 (modern), and the ESP is never written, so it uses snapshot=on.
# The firmware, and so the kernel, run at EL1. To run them at EL2 (the
# kernel then uses VHE): QEMU_MACHINE=virt,virtualization=on QEMU_CPU=max
# The kernel finds its devices in the device tree, which edk2 only passes
# on when QEMU gives it no ACPI tables: hence acpi=off.
QEMU_MACHINE ?= virt
QEMU_CPU     ?= cortex-a72
QEMU_FLAGS = -M $(QEMU_MACHINE),acpi=off -cpu $(QEMU_CPU) -m 256 -no-reboot -nic none \
             -bios $(FIRMWARE) \
             -global virtio-mmio.force-legacy=false \
             -drive if=none,format=raw,file=$(BOOT_IMG),id=esp,snapshot=on \
             -device virtio-blk-pci,drive=esp \
             -drive if=none,format=raw,file=$(1),id=fs \
             -device virtio-blk-device,drive=fs

# The console is the serial port, in the terminal. Quit with Ctrl-A, then a
# lowercase x (not X or Ctrl-X).
QEMU_RUN_FLAGS := -nographic

TEST_INPUT := serial
