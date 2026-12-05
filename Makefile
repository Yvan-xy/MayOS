# MayOS build system.
#
# Everything is built out of tree under build/<arch>/. The toolchains live in
# the Docker image described by ./Dockerfile; run targets through
# scripts/dev.sh:
#
#   scripts/dev.sh make [ARCH=x86|aarch64] [target]
#
#   (default)   kernel, boot image, user programs, filesystem disk
#   run         boot in QEMU, the console in the terminal
#   test        headless boot + shell smoke test + systest
#   debug       like run, but QEMU waits for gdb on :1234
#   reset-fs    discard changes made to the filesystem disk
#   test-all    test every architecture
#
# Generic rules are here; what differs between machines (toolchain, flags,
# drivers, boot image, QEMU command line) is in src/arch/<arch>/arch.mk.

.DEFAULT_GOAL := all

ARCH    ?= x86
ARCHES  := $(patsubst src/arch/%/arch.mk,%,$(wildcard src/arch/*/arch.mk))
SRC     := src
ARCHDIR := $(SRC)/arch/$(ARCH)
BUILD   := build/$(ARCH)
PYTHON  := python3

ifeq ($(wildcard $(ARCHDIR)/arch.mk),)
$(error unknown ARCH '$(ARCH)': no $(ARCHDIR)/arch.mk (have: $(ARCHES)))
endif

# The filesystem disk (16 MB): one partition, mounted as /.
FS_IMG     := $(BUILD)/fs.img
FS_SECTORS := 32768

# Files copied into every new filesystem, besides the user programs in /bin.
ROOTFS       := rootfs
ROOTFS_FILES := $(shell find $(ROOTFS) -type f)

# The user programs' entry point, built by an arch.mk rule.
CRT0 := $(BUILD)/obj/user/crt0.o

# Drivers every machine has (src/device/): the console, its input, disks.
GENERIC_DEVICES := console tty block

# An arch.mk defines:
#   CC LD AR OBJCOPY STRIP  the toolchain
#   ARCH_CFLAGS             C flags for the kernel and user programs
#   ARCH_KERNEL_CFLAGS      ... the kernel only
#   KERNEL_LDFLAGS          linking build/<arch>/kernel.elf
#   USER_LDFLAGS            linking a user program
#   ARCH_KERNEL_ASM         its assembly files (linked first, in order)
#   ARCH_DRIVERS            the src/device/<name>.c drivers it needs
#   CRT0_SRC                the user programs' entry point
#   BOOT_IMG                what the firmware boots, with a rule to make it
#   QEMU_FLAGS(fs image)    the machine, without display and serial options
#   QEMU_RUN_FLAGS          display/serial options for `make run`
#   TEST_INPUT              how tools/qemu_shell.py types: monitor or serial
#   rules for $(BUILD)/obj/kernel/%.o and $(CRT0) from its assembly files
include $(ARCHDIR)/arch.mk

# ------------------------------------------------------------------ flags --

BASE_CFLAGS   := $(ARCH_CFLAGS) -nostdinc -fno-builtin -ffreestanding -fno-stack-protector \
                 -fno-asynchronous-unwind-tables -g -MMD -MP
# Kernel and user code see different headers; src/include/common holds the
# ones they share (freestanding C headers and the syscall ABI, <mayos/*.h>).
# Warnings are errors: the toolchain is pinned by the Docker image.
KERNEL_CFLAGS := $(BASE_CFLAGS) $(ARCH_KERNEL_CFLAGS) \
                 -I$(SRC)/include -I$(ARCHDIR)/include -I$(SRC)/include/common \
                 -Wall -Werror -O -fomit-frame-pointer -finline-functions
USER_CFLAGS   := $(BASE_CFLAGS) -I$(SRC)/user/include -I$(SRC)/user/arch/$(ARCH) \
                 -I$(SRC)/include/common -Wall -Werror -O -fomit-frame-pointer

# ---------------------------------------------------------------- sources --

# src/common is compiled into both the kernel and the user library.
COMMON_SRCS := $(wildcard $(SRC)/common/*.c)

KERNEL_SRCS := $(SRC)/main.c \
               $(wildcard $(ARCHDIR)/*.c) \
               $(wildcard $(SRC)/kernel/*.c) \
               $(wildcard $(SRC)/lib/*.c) \
               $(wildcard $(SRC)/fs/*.c) \
               $(patsubst %,$(SRC)/device/%.c,$(GENERIC_DEVICES) $(ARCH_DRIVERS)) \
               $(COMMON_SRCS)

KERNEL_OBJS := $(patsubst $(SRC)/%,$(BUILD)/obj/kernel/%.o,$(basename $(ARCH_KERNEL_ASM))) \
               $(patsubst $(SRC)/%.c,$(BUILD)/obj/kernel/%.o,$(KERNEL_SRCS))

ULIB_SRCS := $(wildcard $(SRC)/user/lib/*.c) $(COMMON_SRCS)
ULIB_OBJS := $(patsubst $(SRC)/%.c,$(BUILD)/obj/user/%.o,$(ULIB_SRCS))
ULIB      := $(BUILD)/libMay.a

# Every directory src/user/<prog>/ (except lib, include and arch) is a
# program: its .c files link into build/<arch>/user/<prog>, installed as
# /bin/<prog>.
USER_PROG_NAMES := $(filter-out lib include arch,$(patsubst $(SRC)/user/%/,%,$(wildcard $(SRC)/user/*/)))
USER_PROGS      := $(addprefix $(BUILD)/user/,$(USER_PROG_NAMES))
USER_PROG_SRCS  := $(foreach p,$(USER_PROG_NAMES),$(wildcard $(SRC)/user/$(p)/*.c))

# Stripped copies, laid out as they appear in the filesystem.
STAGING      := $(BUILD)/staging
STAGED_PROGS := $(patsubst $(BUILD)/user/%,$(STAGING)/bin/%,$(USER_PROGS))

DEPS := $(KERNEL_OBJS:.o=.d) $(ULIB_OBJS:.o=.d) \
        $(patsubst $(SRC)/%.c,$(BUILD)/obj/user/%.d,$(USER_PROG_SRCS))

TEST_DIR := $(BUILD)/test
QEMU_EXTRA ?=

# $(call populate_fs,IMAGE): copy rootfs/ and the user programs (to /bin) in.
# Files already there are replaced, so this can run again on a used image.
define populate_fs
	$(PYTHON) tools/mayfs.py $(1) install $(ROOTFS) /
	$(PYTHON) tools/mayfs.py $(1) install $(STAGING) /
endef

# ---------------------------------------------------------------- targets --

.PHONY: all kernel user run debug test test-dirfill test-all reset-fs clean

all: $(BOOT_IMG) $(BUILD)/fs.installed user

kernel: $(BUILD)/kernel.elf

user: $(ULIB) $(USER_PROGS)

# Kernel ---------------------------------------------------------------------

$(BUILD)/obj/kernel/%.o: $(SRC)/%.c
	@mkdir -p $(@D)
	$(CC) $(KERNEL_CFLAGS) -c -o $@ $<

$(BUILD)/kernel.elf: $(KERNEL_OBJS) $(ARCHDIR)/kernel.ld
	$(LD) $(KERNEL_LDFLAGS) -T $(ARCHDIR)/kernel.ld -o $@ $(KERNEL_OBJS)

# The filesystem disk ---------------------------------------------------------

# Created once and kept between runs, so files made in the OS survive;
# `make reset-fs` starts over.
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
	$(STRIP) -o $@ $<

# User programs --------------------------------------------------------------

$(BUILD)/obj/user/%.o: $(SRC)/%.c
	@mkdir -p $(@D)
	$(CC) $(USER_CFLAGS) -c -o $@ $<

$(ULIB): $(CRT0) $(ULIB_OBJS)
	rm -f $@
	$(AR) rcs $@ $^

# $(call USER_PROG_RULE,name): link src/user/name/*.c into build/<arch>/user/name
define USER_PROG_RULE
$(BUILD)/user/$(1): $(CRT0) $(patsubst $(SRC)/%.c,$(BUILD)/obj/user/%.o,$(wildcard $(SRC)/user/$(1)/*.c)) $(ULIB)
	@mkdir -p $$(@D)
	$(LD) $(USER_LDFLAGS) -e __start -o $$@ $$^
endef
$(foreach p,$(USER_PROG_NAMES),$(eval $(call USER_PROG_RULE,$(p))))

# Running --------------------------------------------------------------------

run: all
	$(QEMU) $(call QEMU_FLAGS,$(FS_IMG)) $(QEMU_RUN_FLAGS) $(QEMU_EXTRA)

debug: all
	$(QEMU) $(call QEMU_FLAGS,$(FS_IMG)) $(QEMU_RUN_FLAGS) -s -S $(QEMU_EXTRA)

# Tests boot a new filesystem disk with the current rootfs/ and user
# programs, then check the disk's consistency after QEMU exits.
define fresh_test_image
	rm -rf $(TEST_DIR) && mkdir -p $(TEST_DIR)
	$(PYTHON) tools/mayfs.py $(TEST_DIR)/fs.img mkfs --sectors $(FS_SECTORS)
	$(call populate_fs,$(TEST_DIR)/fs.img)
endef

TEST_RUN = $(PYTHON) tools/qemu_shell.py --input $(TEST_INPUT) \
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
	    -c 'cat logo.txt' -e 'by dyf' -c 'nosuchprogram' -e 'command not found' \
	    -c 'ls / | cat' -e 'logo.txt' -c 'cat</logo.txt|cat|cat' -e 'by dyf' \
	    -c 'ls / > /list' -c 'pwd>>/list' -c 'cat /list' -e 'logo.txt' -e '^/$$' -c 'rm /list' \
	    -c 'ps | cat' -e 'COMMAND' -e '\bsh\b' \
	    -c 'sleep 0.1' -e 'status: 0' -c 'sleep x' -e 'usage' \
	    -C '/bin/systest spin' -w spinning -k ctrl-c -e '\^C' -e 'Interrupt' \
	    -C '/bin/systest spin' -w spinning -k ctrl-z -e '\^Z' -e '^\[1\]\+ +Stopped +/bin/systest spin$$' \
	    -c 'jobs' -e '^\[1\]\+ +Stopped +/bin/systest spin$$' \
	    -c 'bg' -e 'Running +/bin/systest spin &' -c 'jobs' -e 'Running' \
	    -C 'fg' -w 'systest spin' -k ctrl-c -e 'Interrupt' -c 'jobs' -n 'systest' \
	    -c 'sleep 100 &' -e '^\[1\] [0-9]+$$' -c 'jobs' -e '^\[1\]\+ +Running +sleep 100 &$$' \
	    -c 'kill %1' -c 'jobs' -n 'Running' \
	    -c 'sleep 0.05 &' -c 'sleep 0.2' -e '^\[1\]\+ +Done +sleep 0.05$$' \
	    -c 'cat &' -c 'sleep 0.1' -c 'jobs' -e '^\[1\]\+ +Stopped \(tty input\) +cat$$' -n '(?s)Stopped.*Stopped' \
	    -C 'fg' -w '^cat$$' -C 'hi' -w 'hi' -k ctrl-d -e 'status: 0' \
	    -c 'cat &' -c 'sleep 0.1' -c 'kill %1' -c 'jobs' -n 'Stopped' \
	    -c 'sleep 100 &' -c 'kill 0' -c 'kill foo' -e 'not a pid' -c 'jobs' -e 'Running' \
	    -c 'kill %1' -c 'jobs' -n 'Running' \
	    -c 'fg' -e 'no such job' -c 'ls / & pwd' -e 'syntax error' \
	    -c '/bin/systest' -e 'systest done: [0-9]+ passed, 0 failed'
	$(PYTHON) tools/mayfs.py $(TEST_DIR)/fs.img check

# Slow: fills a directory past its 12 direct blocks and empties it again.
test-dirfill: all
	$(fresh_test_image)
	$(TEST_RUN) --timeout 900 \
	    -c '/bin/systest dirfill' -e 'systest done: [0-9]+ passed, 0 failed'
	$(PYTHON) tools/mayfs.py $(TEST_DIR)/fs.img check

test-all:
	@set -e; for a in $(ARCHES); do echo "=== ARCH=$$a"; $(MAKE) --no-print-directory ARCH=$$a test; done

clean:
	rm -rf $(BUILD)

-include $(DEPS)
