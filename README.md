# MayOS

A toy kernel which comes with some user routines. It runs on two machines:

* `x86`: 32-bit i386 on a PC, booted by its own BIOS boot loader
* `aarch64`: 64-bit ARM on QEMU's `virt` machine, booted by UEFI firmware and
  [Limine](https://github.com/Limine-Bootloader/Limine)

![mayos](https://github.com/Explainaur/MayOS/blob/master/Mayos.png?raw=true)

### Build requirements

Only Docker is needed. The toolchains (gcc for i386 and aarch64, nasm, QEMU, the
edk2 UEFI firmware, Limine, mtools, Python) live in the image described by
`Dockerfile`, built for `linux/amd64` so it also works on Apple Silicon.
`scripts/dev.sh` builds the image on first use and runs commands in one long-lived
container per checkout (`docker exec`), with the repository mounted at `/mayos`.
The container is recreated automatically when the `Dockerfile` changes;
`scripts/dev.sh --stop` removes it.

### How to build and run

```shell
git clone https://github.com/Explainaur/MayOS.git
cd MayOS
scripts/dev.sh make                   # build for x86 into build/x86/
scripts/dev.sh make run               # boot in QEMU, the console (a serial port) in the terminal
scripts/dev.sh make test              # boot headlessly, run shell commands and /bin/systest
scripts/dev.sh make ARCH=aarch64 run  # the same for aarch64, in build/aarch64/
scripts/dev.sh make test-all          # test every architecture
```

`ARCH` picks the machine (`x86` by default) for every target. On aarch64 the kernel
runs at EL1; `QEMU_MACHINE=virt,virtualization=on QEMU_CPU=max` boots the firmware at
EL2 instead, and the kernel then runs at EL2 with VHE.

`make run` puts the console in the terminal through the serial port (`-nographic`) on
both machines. To quit, press `Ctrl-A`, let go, then press a lowercase `x` (no Shift,
no Ctrl): QEMU ignores `X` and `Ctrl-X`. `Ctrl-A` then `c` toggles the QEMU monitor,
and `Ctrl-A` then `h` lists the other keys.

On x86, `make run-vga` shows the VGA screen instead (`-display curses`), typed into
through the PS/2 keyboard; console output also goes to `build/x86/serial.log`. To quit,
open the QEMU monitor with `Alt-2` and type `quit`. QEMU only sees `Alt-2` if `Esc`
and `2` arrive together: pressed one after the other they usually reach the guest as
two keys. On a Mac, set the terminal to use Option as Meta (or Esc+) and press
`Option-2`.

Other targets:

* `make run-vga` (x86): the VGA screen in the terminal, see above
* `make debug`: like `run`, but QEMU waits for gdb on port 1234
  (`build/<arch>/kernel.elf` has symbols)
* `make test-dirfill`: slow test that fills a directory past its direct blocks
* `make reset-fs`: throw away changes made to the filesystem disk
* `make clean`: remove `build/<arch>/`

`make test` boots a newly made filesystem disk, types a few shell commands and runs
`/bin/systest` (`src/user/systest`, which exercises the syscalls), then checks the
disk with `tools/mayfs.py check`.

The disks are built from source, per architecture:

* The boot disk. x86: `build/x86/boot.img` (sda, 1 MB) with the MBR at sector 0, the
  loader at sector 2 and the kernel at sector 9. aarch64: `build/aarch64/esp.img`, an
  EFI system partition (FAT) with Limine's `BOOTAA64.EFI` and `limine.conf` in
  `/EFI/BOOT` and the kernel ELF in `/boot`, on virtio-blk-pci.
* The filesystem disk, `build/<arch>/fs.img` (16 MB): one partition, mounted as `/`
  (`sdb1` on x86's IDE, `vda1` on aarch64's virtio-mmio). It is created on the first
  build (`tools/mayfs.py mkfs`) and kept between runs, so files made in the OS
  survive. Every build copies in `rootfs/` and the user programs (stripped, to
  `/bin`). `make reset-fs` starts over with a new disk.

`tools/mayfs.py` reads and writes the filesystem from the host (`mkfs`, `ls`, `get`, `put`,
`install`, `mkdir`, `rm`, `check`), e.g. `python3 tools/mayfs.py build/x86/fs.img ls /bin`.
Don't use it on an image that QEMU has open.

`tools/qemu_shell.py` boots QEMU, types into the shell (through the PS/2 keyboard on
x86, the serial port on aarch64) and checks the output; run it with `-h` to write
your own scenarios.

### Source layout

* `src/kernel/`: threads and scheduling, processes, fork/exec/exit, signals, physical
  memory and `kmalloc`, the timer tick and sleeping, the syscall boundary (`syscall.c`).
  `src/include/kernel/arch.h`, `mmu.h`, `context.h` and `signal.h` list what an
  architecture must provide.
* `src/arch/<arch>/`: everything specific to a CPU and its board: entry, traps and
  interrupt controller, page tables (`paging.c` / `mmu.c`), thread stacks and trap
  frames (`context.c`), signal frames (`signal.c`), the memory map
  (`include/arch/layout.h`), the linker script,
  and `arch.mk`, the build settings (toolchain, drivers, boot image, QEMU command).
  * `x86/`: i386, with the BIOS boot loader in `x86/boot/` (real mode to protected
    mode, paging, loads the kernel), GDT/TSS/IDT, the 8259 PIC.
  * `aarch64/`: AArch64 at EL1 with 4 KB pages and 48-bit addresses, entered from
    Limine (`limine.h` is the protocol's header), GICv2, the generic timer. It finds
    its devices (UART, GIC, timer interrupts, virtio-mmio slots) in the device tree
    Limine passes on (`board.c`, with the generic parser in `src/lib/fdt.c`). edk2
    only passes one when QEMU gives it no ACPI tables, so QEMU runs with `acpi=off`;
    without a device tree the kernel assumes QEMU virt's map (`include/arch/virt.h`).
* `src/device/`: drivers. Generic: the console (`console.c`, a byte stream with ANSI
  escapes written to every output), console input (`tty.c`), disks and MBR
  partitions (`block.c`). PC: VGA text, 8250 UART, PS/2 keyboard, 8253 timer, IDE.
  QEMU virt: PL011 UART, virtio-blk over virtio-mmio.
* `src/fs/`, `src/lib/`: the filesystem, kernel support code (exec, printk, locks, the
  device tree parser).
* `src/common/`, `src/include/common/`: code and headers shared by the kernel and user
  programs, including the syscall ABI (`<mayos/*.h>`).
* `src/user/`: the user library (`lib/`, `include/`), one directory per program, and
  `arch/<arch>/` for what differs: `crt0`, the syscall instruction and the code signal
  handlers return to (`syscall_arch.h`), and what systest probes (`arch_test.h`).

To add an architecture, add `src/arch/<arch>/` (with its `arch.mk`) and
`src/user/arch/<arch>/`, implementing the interfaces in `src/include/kernel/arch.h`.

### Syscalls

The numbers are in `src/include/common/mayos/syscall.h` and the user-side wrappers in
`src/user/include/unistd.h`, `signal.h` and `dirent.h`: getpid, getppid, fork, waitpid,
execv, exit, ps, brk/sbrk, open, close, read, write, lseek, pipe, dup2, unlink, stat,
mkdir, rmdir, chdir, getcwd, opendir, readdir, rewinddir, closedir, putchar, clear,
msleep, uptime, alarm, kill, sigaction, sigprocmask, sigreturn, pause, setpgid, getpgid,
tcsetpgrp, tcgetpgrp. Every syscall takes up to three
register-sized arguments: on x86 the number goes in `eax` and the arguments in `ebx`,
`ecx`, `edx` (`int $0x80`); on aarch64 the number in `x8` and the arguments in
`x0`-`x2` (`svc #0`). `malloc`/`free` are in the user library, on top of `sbrk`.
`read` returns 0 at the end of a file; `readdir` copies the entry into the caller's
memory. `msleep` sleeps a number of milliseconds (the user library's `sleep` takes
seconds) and `uptime` gives the milliseconds since boot, both counted in timer ticks
(1000 a second).

Signals work as on Unix, with Linux's numbers (`<mayos/signal.h>`): `kill` sends one,
`sigaction` (or `signal`) installs a handler, `sigprocmask` blocks some. A signal's
default action terminates, stops or ignores the process; SIGKILL and SIGSTOP can't be
caught or blocked, and SIGCONT continues a stopped process. The kernel acts on pending
signals whenever a process returns to user mode, so a signal reaches even a program
spinning in a loop, and wakes one blocked in `read`, `waitpid`, `msleep` or `pause`: the
syscall then fails (`msleep` returns the milliseconds left), or with `SA_RESTART` (which
`signal` sets) starts over; one that stops the process only pauses the syscall. A handler
runs on a frame the kernel pushes on the user stack, with the interrupted registers and
FP state; it returns into the user library, which calls `sigreturn`. A program that
faults is killed by SIGSEGV, SIGILL, SIGFPE or SIGBUS; writing to a pipe nobody reads
sends SIGPIPE; `alarm` sends SIGALRM. `waitpid` reports how a child ended or stopped,
encoded as on Linux (`WIFEXITED`, `WTERMSIG`, ... in `<mayos/wait.h>`).

Processes belong to process groups (`setpgid`; a child starts in its parent's), and
`kill(-pgid, sig)` signals a whole group. The console has a foreground group
(`tcsetpgrp`): Ctrl-C, Ctrl-Z and Ctrl-\ send it SIGINT, SIGTSTP and SIGQUIT, and a
process of another group that reads the console gets SIGTTIN, which stops it until it
is continued (if it ignores SIGTTIN, the read fails).

### How to write user program for MayOS

Each directory `src/user/<name>/` is a program: `make user` compiles its `.c` files, links
them with the user library `build/<arch>/libMay.a` and writes the ELF file to
`build/<arch>/user/<name>`, which every build installs as `/bin/<name>`. For example,
`src/user/cat/` becomes `/bin/cat`. The shell looks for bare command names in `/bin`
(its fixed `PATH`), so `cat` runs `/bin/cat`; a name with a `/` is a path.

The first process is `/bin/init` (`src/user/init`), which runs the shell `/bin/sh`
(`src/user/sh`) and restarts it if it exits. The shell joins commands with `|` and
redirects them with `<`, `>` and `>>`, e.g. `ls / | cat > /list`; builtins work in
pipelines too. `cat` with no file copies its input, and Ctrl-D ends input typed at the
console. `sleep 2` (or `sleep 0.5`) waits that many seconds.

The shell does job control: each command line runs in a process group of its own, a
job. Ctrl-C interrupts the job in the foreground and Ctrl-Z stops it; a line ending in
`&` runs in the background. `jobs` lists the jobs, `fg %N` and `bg %N` continue job N
in the foreground or background (the newest one, marked `+`, without `%N`), and
`kill [-SIG] %N|pid` signals one (`kill -l` lists the signals). Before each prompt the
shell says which background jobs have ended or stopped.

Programs see the headers in `src/user/include` (`stdio.h`, `stdlib.h`, `string.h`,
`unistd.h`, `signal.h`, `dirent.h`, `assert.h`) and `src/include/common`, which the kernel
shares: freestanding C headers and the syscall ABI (`<mayos/syscall.h>`, `<mayos/fs.h>`,
`<mayos/signal.h>`, `<mayos/wait.h>`). They
never include kernel headers. The console understands ANSI colour codes
(`printf("\033[32mgreen\033[0m")`). Programs may use floating point and SIMD: the
kernel saves those registers when it switches threads (x87/SSE with `fxsave` on x86,
`q0`-`q31` with FPCR/FPSR on aarch64); fork copies them and exec resets them. The
kernel itself is built with `-mgeneral-regs-only` and never touches them.


### License

[GNU General Public License Version 3](https://github.com/Explainaur/MayOS/blob/master/LICENSE)

### References

- 操作系统真相还原
- Linux内核解析
- [Bran's Kernel Developments Toturial](http://www.osdever.net/bkerndev/Docs/gettingstarted.htm)
