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
# Same size as the original bochs disk: 121 cylinders * 16 heads * 63 sectors.
HD_SECTORS := 121968

# The filesystem disk (sdb) is copied from the repository on first use, so
# running the OS never modifies the committed image.
FS_IMAGE := hd80M.img

# ------------------------------------------------------------------ flags --

BASE_CFLAGS   := -m32 -nostdinc -fno-builtin -fno-stack-protector -fno-pie \
                 -fno-asynchronous-unwind-tables -g -I$(SRC)/include -MMD -MP
# Warnings are errors: the toolchain is pinned by the Docker image.
KERNEL_CFLAGS := $(BASE_CFLAGS) -Wall -Werror -O -fomit-frame-pointer -finline-functions
USER_CFLAGS   := $(BASE_CFLAGS) -Wall -Werror -O -fomit-frame-pointer
# kernel.bin is a flat image: the ELF's segment permissions don't matter.
KERNEL_LDFLAGS := -m elf_i386 -T $(SRC)/kernel.ld --no-warn-rwx-segments

# ---------------------------------------------------------------- sources --

# User-library files that are also linked into the kernel: init and the shell
# are kernel functions that run in ring 3 and call printf/fork/wait.
KERNEL_SRCS := $(SRC)/main.c \
               $(wildcard $(SRC)/kernel/*.c) \
               $(wildcard $(SRC)/lib/*.c) \
               $(wildcard $(SRC)/device/*.c) \
               $(wildcard $(SRC)/fs/*.c) \
               $(addprefix $(SRC)/lib/user/,stdio.c syscall.c assert.c)

# start.o must come first: it holds __start at the kernel entry address.
KERNEL_OBJS := $(BUILD)/obj/kernel/start.o \
               $(patsubst $(SRC)/%.c,$(BUILD)/obj/kernel/%.o,$(KERNEL_SRCS))

ULIB_SRCS := $(addprefix $(SRC)/lib/user/,stdio.c string.c syscall.c assert.c)
ULIB_OBJS := $(patsubst $(SRC)/%.c,$(BUILD)/obj/user/%.o,$(ULIB_SRCS))
CRT0      := $(BUILD)/obj/user/crt0.o
ULIB      := $(BUILD)/libMay.a

# Every src/user/<prog>.c or src/user/<dir>/<prog>.c becomes build/user/<prog>.
USER_PROG_SRCS := $(wildcard $(SRC)/user/*.c) $(wildcard $(SRC)/user/*/*.c)
USER_PROGS     := $(foreach s,$(USER_PROG_SRCS),$(BUILD)/user/$(basename $(notdir $(s))))

DEPS := $(KERNEL_OBJS:.o=.d) $(ULIB_OBJS:.o=.d) \
        $(patsubst $(SRC)/%.c,$(BUILD)/obj/user/%.d,$(USER_PROG_SRCS))

# ------------------------------------------------------------------- qemu --

# The kernel never writes sda, so it is opened with snapshot=on (read-only
# base file): several QEMU instances can share it, e.g. `make run` and
# `make test` at the same time. Each instance needs its own sdb image.
QEMU_FLAGS = -M pc -m 32 -no-reboot \
             -drive file=$(BUILD)/hd.img,format=raw,if=ide,index=0,media=disk,snapshot=on \
             -drive file=$(1),format=raw,if=ide,index=1,media=disk
QEMU_EXTRA ?=

TEST_DIR := $(BUILD)/test

# $(call install_user_progs,IMAGE): copy every user program, stripped, to /bin.
define install_user_progs
	@for p in $(USER_PROGS); do \
	    strip -o $(1).strip.tmp $$p && \
	    $(PYTHON) tools/mayfs.py $(1) put $(1).strip.tmp /bin/$$(basename $$p) || exit 1; \
	    echo "  installed /bin/$$(basename $$p)"; \
	done; rm -f $(1).strip.tmp
endef

# ---------------------------------------------------------------- targets --

.PHONY: all kernel user run debug test test-dirfill reset-fs clean

all: $(BUILD)/hd.img $(BUILD)/hd80M.installed $(BUILD)/kernel.elf user

kernel: $(BUILD)/kernel.bin

user: $(ULIB) $(USER_PROGS)

# Kernel ---------------------------------------------------------------------

$(BUILD)/obj/kernel/%.o: $(SRC)/%.c
	@mkdir -p $(@D)
	$(CC) $(KERNEL_CFLAGS) -c -o $@ $<

$(BUILD)/obj/kernel/%.o: $(SRC)/%.s
	@mkdir -p $(@D)
	$(NASM) -f elf -o $@ $<

$(BUILD)/kernel.elf: $(KERNEL_OBJS) $(SRC)/kernel.ld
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
$(BUILD)/hd.img: $(BUILD)/mbr.bin $(BUILD)/loader.bin $(BUILD)/kernel.bin
	@size=$$(stat -c %s $(BUILD)/loader.bin); max=$$(( $(LOADER_MAX_SECTORS) * 512 )); \
	if [ $$size -gt $$max ]; then \
	    echo "error: loader.bin is $$size bytes but the MBR only reads $$max"; exit 1; \
	fi
	rm -f $@.tmp
	dd if=/dev/zero          of=$@.tmp bs=512 count=0 seek=$(HD_SECTORS) status=none
	dd if=$(BUILD)/mbr.bin    of=$@.tmp bs=512 conv=notrunc status=none
	dd if=$(BUILD)/loader.bin of=$@.tmp bs=512 seek=2 conv=notrunc status=none
	dd if=$(BUILD)/kernel.bin of=$@.tmp bs=512 seek=9 conv=notrunc status=none
	mv $@.tmp $@

# sdb: partitioned disk holding the MayOS filesystem (sdb1 is mounted as /).
$(BUILD)/hd80M.img: | $(FS_IMAGE)
	@mkdir -p $(@D)
	cp --sparse=never $(FS_IMAGE) $@

# User programs go to /bin. Reinstalled whenever a program changes or the
# image was modified (e.g. by running the OS); installing is idempotent.
$(BUILD)/hd80M.installed: $(BUILD)/hd80M.img $(USER_PROGS) tools/mayfs.py
	$(call install_user_progs,$(BUILD)/hd80M.img)
	@touch $@

reset-fs:
	rm -f $(BUILD)/hd80M.img $(BUILD)/hd80M.installed
	$(MAKE) $(BUILD)/hd80M.installed

# User programs --------------------------------------------------------------

$(BUILD)/obj/user/%.o: $(SRC)/%.c
	@mkdir -p $(@D)
	$(CC) $(USER_CFLAGS) -c -o $@ $<

$(CRT0): $(SRC)/user/start.s
	@mkdir -p $(@D)
	$(NASM) -f elf -o $@ $<

$(ULIB): $(CRT0) $(ULIB_OBJS)
	rm -f $@
	$(AR) rcs $@ $^

define USER_PROG_RULE
$(BUILD)/user/$(basename $(notdir $(1))): $(CRT0) $(patsubst $(SRC)/%.c,$(BUILD)/obj/user/%.o,$(1)) $(ULIB)
	@mkdir -p $$(@D)
	$(LD) -m elf_i386 -e __start -o $$@ $$^
endef
$(foreach s,$(USER_PROG_SRCS),$(eval $(call USER_PROG_RULE,$(s))))

# Running --------------------------------------------------------------------

# The VGA console is drawn in the terminal. Quit with Esc then 2 (QEMU
# monitor), then type "quit". Console output is also logged to build/serial.log.
run: all
	$(QEMU) $(call QEMU_FLAGS,$(BUILD)/hd80M.img) -display curses \
	    -serial file:$(BUILD)/serial.log $(QEMU_EXTRA)

debug: all
	$(QEMU) $(call QEMU_FLAGS,$(BUILD)/hd80M.img) -display curses \
	    -serial file:$(BUILD)/serial.log -s -S $(QEMU_EXTRA)

# Tests boot a fresh copy of the filesystem disk with the current user
# programs, then check the disk's consistency after QEMU exits.
define fresh_test_image
	rm -rf $(TEST_DIR) && mkdir -p $(TEST_DIR)
	cp --sparse=never $(FS_IMAGE) $(TEST_DIR)/hd80M.img
	$(call install_user_progs,$(TEST_DIR)/hd80M.img)
endef

TEST_RUN = $(PYTHON) tools/qemu_shell.py \
           --qemu "$(QEMU) $(call QEMU_FLAGS,$(TEST_DIR)/hd80M.img) $(QEMU_EXTRA)" \
           --log $(TEST_DIR)/console.log

test: all
	$(fresh_test_image)
	$(TEST_RUN) \
	    -c pwd -e '^/$$' \
	    -c ps -e 'PID' -e 'init' -e 'shell' \
	    -c 'ls -l' -e 'Type' \
	    -k ctrl-l -n killed \
	    -K backspace -K backspace -c pwd -e '^/$$' \
	    -K a -K b -K ctrl-u -c pwd -e '^/$$' \
	    -K x -k ctrl-c -e '\^C' \
	    -c 'ls 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16' -e 'exceed' \
	    -c 'mkdir /abcdefghijklmnoXYZ' -e 'longer than 15' -c 'ls /' -n abcdefghijklmno \
	    -c '/bin/cat /logo.txt' -e 'by dyf' \
	    -c '/bin/systest' -e 'systest done: [0-9]+ passed, 0 failed'
	$(PYTHON) tools/mayfs.py $(TEST_DIR)/hd80M.img check

# Slow: fills a directory past its 12 direct blocks and empties it again.
test-dirfill: all
	$(fresh_test_image)
	$(TEST_RUN) --timeout 900 \
	    -c '/bin/systest dirfill' -e 'systest done: [0-9]+ passed, 0 failed'
	$(PYTHON) tools/mayfs.py $(TEST_DIR)/hd80M.img check

clean:
	rm -rf $(BUILD)

-include $(DEPS)
