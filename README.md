# MayOS

A toy kernel which comes with some user routines. (x86 based)

![mayos](https://github.com/Explainaur/MayOS/blob/master/Mayos.png?raw=true)

### Build requirements

Only Docker is needed. The toolchain (gcc, binutils, nasm, QEMU, Python) lives in
the image described by `Dockerfile`, built for `linux/amd64` so it also works on
Apple Silicon. `scripts/dev.sh` builds the image on first use and runs commands in
one long-lived container per checkout (`docker exec`), with the repository mounted at
`/mayos`. The container is recreated automatically when the `Dockerfile` changes;
`scripts/dev.sh --stop` removes it.

### How to build and run

```shell
git clone https://github.com/Explainaur/MayOS.git
cd MayOS
scripts/dev.sh make          # build everything into build/
scripts/dev.sh make run      # boot in QEMU, the VGA console is drawn in the terminal
scripts/dev.sh make test     # boot headlessly and run a few shell commands
```

In `make run`, quit QEMU with `Esc` then `2` (QEMU monitor) and type `quit`.
Console output is also mirrored to COM1 and saved in `build/serial.log`.

Other targets:

* `make debug`: like `run`, but QEMU waits for gdb on port 1234 (`build/kernel.elf` has symbols)
* `make test-dirfill`: slow test that fills a directory past its direct blocks
* `make reset-fs`: throw away changes made to the filesystem disk
* `make clean`: remove `build/`

`make test` boots a newly made filesystem disk, runs a few shell commands and
`/bin/systest` (`src/user/systest`, which exercises the syscalls), then checks the disk
with `tools/mayfs.py check`.

Both disks are built from source:

* `build/boot.img` (sda, 1 MB): MBR at sector 0, loader at sector 2, kernel at sector 9.
* `build/fs.img` (sdb, 16 MB): one partition, `sdb1`, mounted as `/`. It is created on the
  first build (`tools/mayfs.py mkfs`) and kept between runs, so files made in the OS
  survive. Every build copies in `rootfs/` and the user programs (stripped, to `/bin`).
  `make reset-fs` starts over with a new disk.

`tools/mayfs.py` reads and writes the filesystem from the host (`mkfs`, `ls`, `get`, `put`,
`install`, `mkdir`, `rm`, `check`), e.g. `python3 tools/mayfs.py build/fs.img ls /bin`.
Don't use it on an image that QEMU has open.

`tools/qemu_shell.py` drives the shell through the QEMU monitor and checks the output;
run it with `-h` to write your own scenarios.

### Source layout

* `boot/`: BIOS boot: MBR and loader (real mode → protected mode, paging, loads the kernel,
  passes a `struct boot_info`).
* `src/arch/x86/`: everything specific to the i386 CPU: entry and interrupt stubs
  (`start.s`), GDT/TSS, IDT and exceptions, paging (`paging.c`), thread stacks and trap frames
  (`context.c`), the memory map (`include/arch/layout.h`), the linker script.
* `src/kernel/`: threads and scheduling, processes, fork/exec/exit, memory pools and
  `kmalloc`, the syscall boundary (`syscall.c`).
* `src/fs/`, `src/device/`, `src/lib/`: filesystem, drivers (IDE, keyboard, timer, serial),
  kernel support code.
* `src/common/`, `src/include/common/`: code and headers shared by the kernel and user
  programs, including the syscall ABI (`<mayos/*.h>`).
* `src/user/`: the user library (`lib/`, `include/`) and one directory per program.

### Syscalls

The numbers are in `src/include/common/mayos/syscall.h` and the user-side wrappers in
`src/user/include/unistd.h` and `dirent.h`: getpid, fork, wait, execv, exit, ps, brk/sbrk,
open, close, read, write, lseek, unlink, stat, mkdir, rmdir, chdir, getcwd, opendir,
readdir, rewinddir, closedir, putchar, clear. `malloc`/`free` are in the user library, on
top of `sbrk`. `read` returns 0 at the end of a file; `readdir` copies the entry into the
caller's memory.

### How to write user program for MayOS

Each directory `src/user/<name>/` is a program: `make user` compiles its `.c` files, links
them with the user library `build/libMay.a` and writes the ELF file to `build/user/<name>`,
which every build installs as `/bin/<name>`. For example, `src/user/cat/` becomes `/bin/cat`.
The shell has no `PATH` lookup, so run it as `/bin/cat`.

The first process is `/bin/init` (`src/user/init`), which runs the shell `/bin/sh`
(`src/user/sh`) and restarts it if it exits.

Programs see the headers in `src/user/include` (`stdio.h`, `stdlib.h`, `string.h`,
`unistd.h`, `dirent.h`, `assert.h`) and `src/include/common`, which the kernel shares:
freestanding C headers and the syscall ABI (`<mayos/syscall.h>`, `<mayos/fs.h>`). They
never include kernel headers. The console understands ANSI colour codes
(`printf("\033[32mgreen\033[0m")`).


### License

[GNU General Public License Version 3](https://github.com/Explainaur/MayOS/blob/master/LICENSE)

### References

- 操作系统真相还原
- Linux内核解析
- [Bran's Kernel Developments Toturial](http://www.osdever.net/bkerndev/Docs/gettingstarted.htm)
