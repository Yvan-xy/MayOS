# MayOS build system.
#
# Everything is built out of tree under build/. The toolchain lives in the
# Docker image described by ./Dockerfile; run targets through scripts/dev.sh:
#
#   scripts/dev.sh make            kernel, boot loader, user programs, disk images
#   scripts/dev.sh make run        boot in QEMU, VGA console drawn in the terminal
#   scripts/dev.sh make test       headless boot + shell smoke test
#   scripts/dev.sh make debug      like run, but QEMU waits for gdb on :1234
#   scripts/dev.sh make reset-fs   discard changes made to the filesystem disk

BUILD   := build
SRC     := src
BOOT    := boot
# CPU-specific kernel code lives in $(ARCHDIR)
ARCH    := x86
ARCHDIR := $(SRC)/arch/$(ARCH)

CC      := gcc
LD      := ld
AR      := ar
NASM    := nasm
OBJCOPY := objcopy
QEMU    := qemu-system-i386
PYTHON  := python3

# boot/loader.s reads a fixed number of sectors for the kernel, and the MBR a
# fixed number for the loader.
KERNEL_MAX_SECTORS := 200
LOADER_MAX_SECTORS := 4

# sda: boot sectors and kernel (1 MB). sdb: the filesystem disk (16 MB).
BOOT_IMG     := $(BUILD)/boot.img
BOOT_SECTORS := 2048
FS_IMG       := $(BUILD)/fs.img
FS_SECTORS   := 32768

# Files copied into every new filesystem, besides the user programs in /bin.
ROOTFS       := rootfs
ROOTFS_FILES := $(shell find $(ROOTFS) -type f)

# ------------------------------------------------------------------ flags --

BASE_CFLAGS   := -m32 -nostdinc -fno-builtin -fno-stack-protector -fno-pie \
                 -fno-asynchronous-unwind-tables -g -MMD -MP
# Kernel and user code see different headers; src/include/common holds the
# ones they share (freestanding C headers and the syscall ABI, <mayos/*.h>).
# Warnings are errors: the toolchain is pinned by the Docker image.
KERNEL_CFLAGS := $(BASE_CFLAGS) -I$(SRC)/include -I$(ARCHDIR)/include -I$(SRC)/include/common \
                 -Wall -Werror -O -fomit-frame-pointer -finline-functions
USER_CFLAGS   := $(BASE_CFLAGS) -I$(SRC)/user/include -I$(SRC)/user/arch/$(ARCH) -I$(SRC)/include/common \
                 -Wall -Werror -O -fomit-frame-pointer
# kernel.bin is a flat image: the ELF's segment permissions don't matter.
KERNEL_LDFLAGS := -m elf_i386 -T $(ARCHDIR)/kernel.ld --no-warn-rwx-segments

# ---------------------------------------------------------------- sources --

# src/common is compiled into both the kernel and the user library.
COMMON_SRCS := $(wildcard $(SRC)/common/*.c)

KERNEL_SRCS := $(SRC)/main.c \
               $(wildcard $(ARCHDIR)/*.c) \
               $(wildcard $(SRC)/kernel/*.c) \
               $(wildcard $(SRC)/lib/*.c) \
               $(wildcard $(SRC)/device/*.c) \
               $(wildcard $(SRC)/fs/*.c) \
               $(COMMON_SRCS)

# start.o must come first: it holds __start at the kernel entry address.
KERNEL_OBJS := $(BUILD)/obj/kernel/arch/$(ARCH)/start.o \
               $(patsubst $(SRC)/%.c,$(BUILD)/obj/kernel/%.o,$(KERNEL_SRCS))

ULIB_SRCS := $(wildcard $(SRC)/user/lib/*.c) $(COMMON_SRCS)
ULIB_OBJS := $(patsubst $(SRC)/%.c,$(BUILD)/obj/user/%.o,$(ULIB_SRCS))
CRT0      := $(BUILD)/obj/user/crt0.o
ULIB      := $(BUILD)/libMay.a

# Every directory src/user/<prog>/ (except lib, include and arch) is a program:
# its .c files link into build/user/<prog>, installed as /bin/<prog>.
USER_PROG_NAMES := $(filter-out lib include arch,$(patsubst $(SRC)/user/%/,%,$(wildcard $(SRC)/user/*/)))
USER_PROGS      := $(addprefix $(BUILD)/user/,$(USER_PROG_NAMES))
USER_PROG_SRCS  := $(foreach p,$(USER_PROG_NAMES),$(wildcard $(SRC)/user/$(p)/*.c))

# Stripped copies, laid out as they appear in the filesystem.
STAGING      := $(BUILD)/staging
STAGED_PROGS := $(patsubst $(BUILD)/user/%,$(STAGING)/bin/%,$(USER_PROGS))

DEPS := $(KERNEL_OBJS:.o=.d) $(ULIB_OBJS:.o=.d) \
        $(patsubst $(SRC)/%.c,$(BUILD)/obj/user/%.d,$(USER_PROG_SRCS))

# ------------------------------------------------------------------- qemu --

# The kernel never writes sda, so it is opened with snapshot=on (read-only
# base file): several QEMU instances can share it, e.g. `make run` and
# `make test` at the same time. Each instance needs its own sdb image.
QEMU_FLAGS = -M pc -m 32 -no-reboot \
             -drive file=$(BOOT_IMG),format=raw,if=ide,index=0,media=disk,snapshot=on \
             -drive file=$(1),format=raw,if=ide,index=1,media=disk
QEMU_EXTRA ?=

TEST_DIR := $(BUILD)/test

# $(call populate_fs,IMAGE): copy rootfs/ and the user programs (to /bin) in.
# Files already there are replaced, so this can run again on a used image.
define populate_fs
	$(PYTHON) tools/mayfs.py $(1) install $(ROOTFS) /
	$(PYTHON) tools/mayfs.py $(1) install $(STAGING) /
endef

# ---------------------------------------------------------------- targets --

.PHONY: all kernel user run debug test test-dirfill reset-fs clean

all: $(BOOT_IMG) $(BUILD)/fs.installed $(BUILD)/kernel.elf user

kernel: $(BUILD)/kernel.bin

user: $(ULIB) $(USER_PROGS)

# Kernel ---------------------------------------------------------------------

$(BUILD)/obj/kernel/%.o: $(SRC)/%.c
	@mkdir -p $(@D)
	$(CC) $(KERNEL_CFLAGS) -c -o $@ $<

$(BUILD)/obj/kernel/%.o: $(SRC)/%.s
	@mkdir -p $(@D)
	$(NASM) -f elf -o $@ $<

$(BUILD)/kernel.elf: $(KERNEL_OBJS) $(ARCHDIR)/kernel.ld
	$(LD) $(KERNEL_LDFLAGS) -o $@ $(KERNEL_OBJS)

$(BUILD)/kernel.bin: $(BUILD)/kernel.elf
	$(OBJCOPY) -O binary $< $@
	@size=$$(stat -c %s $@); max=$$(( $(KERNEL_MAX_SECTORS) * 512 )); \
	if [ $$size -gt $$max ]; then \
	    echo "error: kernel.bin is $$size bytes but the loader only reads $$max"; \
	    rm -f $@; exit 1; \
	fi

# Boot sectors ---------------------------------------------------------------

$(BUILD)/%.bin: $(BOOT)/%.s $(BOOT)/include/boot.s
	@mkdir -p $(@D)
	$(NASM) -I$(BOOT)/include/ -o $@ $<

# Disk images ----------------------------------------------------------------

# sda: MBR at sector 0, loader at sector 2, kernel at sector 9.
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

# sdb: one partition (sdb1, mounted as /) with the MayOS filesystem. Created
# once and kept between runs, so files made in the OS survive; `make
# reset-fs` starts over.
$(FS_IMG):
	@mkdir -p $(@D)
	$(PYTHON) tools/mayfs.py $@ mkfs --sectors $(FS_SECTORS)

# Copy in rootfs/ and the user programs whenever they change (installing
# replaces files, so it is safe on a used image).
$(BUILD)/fs.installed: $(FS_IMG) $(STAGED_PROGS) $(ROOTFS_FILES) tools/mayfs.py
	$(call populate_fs,$(FS_IMG))
	@touch $@

reset-fs:
	rm -f $(FS_IMG) $(BUILD)/fs.installed
	$(MAKE) $(BUILD)/fs.installed

$(STAGING)/bin/%: $(BUILD)/user/%
	@mkdir -p $(@D)
	strip -o $@ $<

# User programs --------------------------------------------------------------

$(BUILD)/obj/user/%.o: $(SRC)/%.c
	@mkdir -p $(@D)
	$(CC) $(USER_CFLAGS) -c -o $@ $<

$(CRT0): $(SRC)/user/arch/$(ARCH)/crt0.s
	@mkdir -p $(@D)
	$(NASM) -f elf -o $@ $<

$(ULIB): $(CRT0) $(ULIB_OBJS)
	rm -f $@
	$(AR) rcs $@ $^

# $(call USER_PROG_RULE,name): link src/user/name/*.c into build/user/name
define USER_PROG_RULE
$(BUILD)/user/$(1): $(CRT0) $(patsubst $(SRC)/%.c,$(BUILD)/obj/user/%.o,$(wildcard $(SRC)/user/$(1)/*.c)) $(ULIB)
	@mkdir -p $$(@D)
	$(LD) -m elf_i386 -e __start -o $$@ $$^
endef
$(foreach p,$(USER_PROG_NAMES),$(eval $(call USER_PROG_RULE,$(p))))

# Running --------------------------------------------------------------------

# The VGA console is drawn in the terminal. Quit with Esc then 2 (QEMU
# monitor), then type "quit". Console output is also logged to build/serial.log.
run: all
	$(QEMU) $(call QEMU_FLAGS,$(FS_IMG)) -display curses \
	    -serial file:$(BUILD)/serial.log $(QEMU_EXTRA)

debug: all
	$(QEMU) $(call QEMU_FLAGS,$(FS_IMG)) -display curses \
	    -serial file:$(BUILD)/serial.log -s -S $(QEMU_EXTRA)

# Tests boot a new filesystem disk with the current rootfs/ and user
# programs, then check the disk's consistency after QEMU exits.
define fresh_test_image
	rm -rf $(TEST_DIR) && mkdir -p $(TEST_DIR)
	$(PYTHON) tools/mayfs.py $(TEST_DIR)/fs.img mkfs --sectors $(FS_SECTORS)
	$(call populate_fs,$(TEST_DIR)/fs.img)
endef

TEST_RUN = $(PYTHON) tools/qemu_shell.py \
           --qemu "$(QEMU) $(call QEMU_FLAGS,$(TEST_DIR)/fs.img) $(QEMU_EXTRA)" \
           --log $(TEST_DIR)/console.log

test: all
	$(fresh_test_image)
	$(TEST_RUN) \
	    -c pwd -e '^/$$' \
	    -c ps -e 'PID' -e 'init' -e '\bsh\b' \
	    -c 'ls -l' -e 'Type' \
	    -k ctrl-l -n killed \
	    -K backspace -K backspace -c pwd -e '^/$$' \
	    -K a -K b -K ctrl-u -c pwd -e '^/$$' \
	    -K x -k ctrl-c -e '\^C' \
	    -c 'ls 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16' -e 'exceed' \
	    -c 'mkdir /abcdefghijklmnoXYZ' -e 'longer than 15' -c 'ls /' -n abcdefghijklmno \
	    -c '/bin/cat /logo.txt' -e 'by dyf' \
	    -c '/bin/systest' -e 'systest done: [0-9]+ passed, 0 failed'
	$(PYTHON) tools/mayfs.py $(TEST_DIR)/fs.img check

# Slow: fills a directory past its 12 direct blocks and empties it again.
test-dirfill: all
	$(fresh_test_image)
	$(TEST_RUN) --timeout 900 \
	    -c '/bin/systest dirfill' -e 'systest done: [0-9]+ passed, 0 failed'
	$(PYTHON) tools/mayfs.py $(TEST_DIR)/fs.img check

clean:
	rm -rf $(BUILD)

-include $(DEPS)
