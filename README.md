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

`make test` boots a fresh copy of the filesystem disk, runs a few shell commands and
`/bin/systest` (`src/user/systest`, which exercises the syscalls), then checks the disk
with `tools/mayfs.py check`.

Disk layout:

* `build/hd.img` (sda) is generated: MBR at sector 0, loader at sector 2, kernel at sector 9.
* `build/hd80M.img` (sdb) is copied from the committed `hd80M.img` on first use, so running
  the OS never modifies the committed image. `sdb1` is mounted as `/`. Every user program is
  installed to `/bin` on each build.

`tools/mayfs.py` reads and writes the filesystem from the host (`ls`, `get`, `put`, `mkdir`,
`rm`, `check`), e.g. `python3 tools/mayfs.py build/hd80M.img ls /bin`. Don't use it on an
image that QEMU has open.

`tools/qemu_shell.py` drives the shell through the QEMU monitor and checks the output;
run it with `-h` to write your own scenarios.

### Syscalls list

```c
typedef enum _SYSCALL_NR {
    SYS_GETPID,
    SYS_WRITE,
    SYS_MALLOC,
    SYS_FREE,
    SYS_FORK,
    SYS_READ,
    SYS_PUTCHAR,
    SYS_CLEAR,
    SYS_GETCWD,
    SYS_OPEN,
    SYS_CLOSE,
    SYS_LSEEK,
    SYS_UNLINK,
    SYS_MKDIR,
    SYS_OPENDIR,
    SYS_CLOSEDIR,
    SYS_CHDIR,
    SYS_RMDIR,
    SYS_READDIR,
    SYS_REWINDDIR,
    SYS_STAT,
    SYS_PS,
    SYS_EXECV,
    SYS_EXIT,
    SYS_WAIT
} SYSCALL_NR;
```

### How to write user program for MayOS

The MayOS sdk's head file is in the `include/lib/user` and `stdio.h string.h`. Put a program in
`src/user/<name>.c` or `src/user/<name>/<name>.c`; `make user` links it with `build/libMay.a`
and writes the ELF file to `build/user/<name>`.

For example, `src/user/cat/cat.c` becomes `build/user/cat`, installed as `/bin/cat`.
The shell has no `PATH` lookup, so run it as `/bin/cat`.


### License

[GNU General Public License Version 3](https://github.com/Explainaur/MayOS/blob/master/LICENSE)

### References

- 操作系统真相还原
- Linux内核解析
- [Bran's Kernel Developments Toturial](http://www.osdever.net/bkerndev/Docs/gettingstarted.htm)
