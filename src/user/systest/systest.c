/* systest: exercises the syscalls from user space.
 *
 *   /bin/systest            run every test
 *   /bin/systest dirfill    fill a directory past its direct blocks, then empty it
 *   /bin/systest proc       only the process tests (fork, wait, exec, faults)
 *   /bin/systest fault      dereference NULL; the kernel should kill only this process
 *   /bin/systest args ...   (used by the exec test) check the argv it was given
 *   /bin/systest fpreset    (used by the FP test) exit 42 if the FP state is the default
 *   /bin/systest sigexec    (used by the signal tests) exit 42 if exec reset the handlers
 *   /bin/systest spin       print "spinning", then loop until a signal ends it (job control)
 *
 * Prints "FAIL ..." for each failed check and finishes with
 * "systest done: N passed, M failed". The exit status is the failure count.
 */
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <signal.h>
#include <arch_test.h>
#include <syscall_arch.h>
#include <mayos/syscall.h>

static int passed, failed;

static int bss_array[2048];             // must be zero after exec
static int data_value = 0x12345678;     // must survive loading

#define CHECK(name, cond)                                         \
    do {                                                          \
        if (cond) {                                               \
            passed++;                                             \
        } else {                                                  \
            failed++;                                             \
            printf("FAIL %s (systest.c:%d)\n", name, __LINE__);   \
        }                                                         \
    } while (0)

// how a child ended, from waitpid's status
static int exited_with(int status, int code) {
    return WIFEXITED(status) && WEXITSTATUS(status) == code;
}

static int killed_by(int status, int sig) {
    return WIFSIGNALED(status) && WTERMSIG(status) == sig;
}

static char pattern(int i) {
    return 'a' + (i * 7 + i / 512) % 26;
}

static void fill(char* buf, int len, int seed) {
    int i;
    for (i = 0; i < len; i++) {
        buf[i] = pattern(i + seed);
    }
}

static int create_file(const char* path, const char* buf, int len) {
    int fd = open(path, O_CREAT | O_RDWR);
    if (fd < 0) {
        return -1;
    }
    int n = len > 0 ? (int)write(fd, buf, len) : 0;
    close(fd);
    return n;
}

/* Read the whole file into buf, return the byte count or -1. */
static int read_file(const char* path, char* buf, int cap) {
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        return -1;
    }
    int total = 0;
    while (total < cap) {
        int n = read(fd, buf + total, cap - total);
        if (n <= 0) {
            break;
        }
        total += n;
    }
    close(fd);
    return total;
}

static void test_bss(void) {
    int i, zero = 1;
    for (i = 0; i < 2048; i++) {
        if (bss_array[i]) {
            zero = 0;
        }
    }
    CHECK("bss is zeroed", zero);
    CHECK("data segment is loaded", data_value == 0x12345678);
}

static void test_file_roundtrip(int len) {
    const char* path = "/st_file";
    char* buf = malloc(len);
    char* back = malloc(len + 16);
    CHECK("malloc for file test", buf != NULL && back != NULL);
    if (buf == NULL || back == NULL) {
        return;
    }
    fill(buf, len, len);
    CHECK("create + write", create_file(path, buf, len) == len);
    CHECK("read back size", read_file(path, back, len + 16) == len);
    CHECK("read back data", memcmp(buf, back, len) == 0);
    CHECK("unlink", unlink(path) == 0);
    free(buf);
    free(back);
}

/* Appending to a file whose size is a multiple of 512 used to write the new
 * block to LBA 0 of the disk. */
/* 300 KB: past the 12 direct and 128 single-indirect blocks (70 KB), into
 * the double-indirect ones. */
static void test_big_file(void) {
    const int size = 300 * 1024;
    char* buf = malloc(size);
    char* back = malloc(size);
    if (buf == NULL || back == NULL) {
        CHECK("malloc for the big file", 0);
        return;
    }
    int i;
    for (i = 0; i < size; i++) {
        buf[i] = (char)(i * 7 + i / 512);
    }
    int fd = open("/st_big", O_CREAT | O_RDWR);
    CHECK("write a 300 KB file", fd >= 0 && write(fd, buf, size) == size);
    close(fd);

    STAT st;
    CHECK("its size", stat("/st_big", &st) == 0 && st.st_size == (uint32_t)size);
    fd = open("/st_big", O_RDONLY);
    memset(back, 0, size);
    CHECK("read it back", read(fd, back, size) == size && memcmp(buf, back, size) == 0);
    const int deep = 290 * 1024 + 3;    // in the double-indirect range
    memset(back, 0, 100);
    CHECK("read deep inside it",
          lseek(fd, deep, SEEK_SET) == deep && read(fd, back, 100) == 100
          && memcmp(buf + deep, back, 100) == 0);
    close(fd);
    CHECK("unlink it", unlink("/st_big") == 0);
    free(buf);
    free(back);
}

static void test_append_at_block_boundary(void) {
    const char* path = "/st_append";
    char buf[700], back[720];
    fill(buf, 700, 3);
    CHECK("create 512-byte file", create_file(path, buf, 512) == 512);

    int fd = open(path, O_RDWR);
    CHECK("reopen for append", fd >= 0);
    CHECK("seek to end", lseek(fd, 0, SEEK_END) == 512);
    CHECK("append", (int)write(fd, buf + 512, 188) == 188);
    close(fd);

    CHECK("appended size", read_file(path, back, 720) == 700);
    CHECK("appended data", memcmp(buf, back, 700) == 0);
    unlink(path);
}

static void test_overwrite_and_seek(void) {
    const char* path = "/st_seek";
    char back[16];
    CHECK("create seek file", create_file(path, "0123456789", 10) == 10);

    int fd = open(path, O_RDWR);
    CHECK("seek set", lseek(fd, 3, SEEK_SET) == 3);
    CHECK("overwrite", (int)write(fd, "abc", 3) == 3);
    CHECK("seek cur", lseek(fd, 1, SEEK_CUR) == 7);
    CHECK("seek end", lseek(fd, 0, SEEK_END) == 10);
    CHECK("seek before start fails", lseek(fd, -1, SEEK_SET) == -1);
    close(fd);

    memset(back, 0, sizeof(back));
    CHECK("overwritten size", read_file(path, back, 16) == 10);
    CHECK("overwritten data", memcmp(back, "012abc6789", 10) == 0);
    unlink(path);
}

/* fork shares open files: a child closing its copy (or exiting) must not
 * close the parent's. */
static void test_fork_shared_fd(void) {
    const char* path = "/st_shared";
    char back[8];
    CHECK("create shared file", create_file(path, "abcdef", 6) == 6);
    int fd = open(path, O_RDONLY);
    CHECK("open shared file", fd >= 0);
    CHECK("read before fork", read(fd, back, 3) == 3 && !memcmp(back, "abc", 3));
    int pid = fork();
    if (pid == 0) {
        close(fd);
        exit(0);
    }
    int status = 0;
    CHECK("child closes its fd", pid > 0 && wait(&status) == pid && status == 0);
    CHECK("parent fd still works", read(fd, back, 3) == 3 && !memcmp(back, "def", 3));
    CHECK("close shared file", close(fd) == 0);
    CHECK("closing it twice fails", close(fd) == -1);
    CHECK("closing a bad fd fails", close(7) == -1 && close(-5) == -1 && close(100) == -1);
    unlink(path);
}

/* opendir handles belong to the process that opened them. */
static void test_dir_handles(void) {
    PDIR d = opendir("/bin");
    CHECK("opendir", d != NULL);
    int pid = fork();
    if (pid == 0) {
        // the parent's handle: closing it here used to free it under the parent
        exit(closedir(d) == -1 && readdir(d) == NULL ? 0 : 1);
    }
    int status = 0;
    CHECK("child can't close the parent's dir", pid > 0 && wait(&status) == pid && status == 0);
    CHECK("parent's dir still works", readdir(d) != NULL);
    CHECK("closedir", closedir(d) == 0);
    CHECK("closedir twice fails", closedir(d) == -1);
    PDIR root = opendir("/");
    CHECK("opendir /", root != NULL && readdir(root) != NULL && closedir(root) == 0);
}

/* Only one writer at a time, including the one that created the file. */
static void test_write_deny(void) {
    const char* path = "/st_wd";
    int creator = open(path, O_CREAT | O_RDWR);
    CHECK("create for writing", creator >= 0);
    CHECK("second writer refused", open(path, O_RDWR) == -1);
    int reader = open(path, O_RDONLY);
    CHECK("reader allowed", reader >= 0);
    close(reader);
    close(creator);
    int writer = open(path, O_RDWR);
    CHECK("writer allowed after close", writer >= 0);
    close(writer);
    unlink(path);
}

/* Syscalls reject pointers to kernel memory or to unmapped addresses, and
 * user code can't touch kernel memory at all. */
static intptr_t raw_syscall(intptr_t nr) {
    return __syscall3(nr, 0, 0, 0);
}

static int killed_by_touching(volatile char* addr, int write) {
    int pid = fork();
    if (pid == 0) {
        if (write) {
            *addr = 1;
        } else {
            (void)*addr;
        }
        exit(0);
    }
    int status = 0;
    return pid > 0 && wait(&status) == pid && killed_by(status, SIGSEGV);
}

/* i386: a process may load a null selector into ds/es before int 0x80;
 * the kernel must still run the syscall with its own segments. (QEMU's TCG
 * doesn't fault on accesses through a null data segment, so under QEMU this
 * passes even without the fix in start.s; real CPUs and bochs raise #GP.) */
static void test_null_segment_syscall(void) {
#ifdef __i386__
    int pid = fork();
    if (pid == 0) {
        int32_t ret;
        asm volatile("mov %%ds, %%cx\n"
                     "xor %%edx, %%edx\n"
                     "mov %%dx, %%ds\n"
                     "mov %%dx, %%es\n"
                     "int $0x80\n"
                     "mov %%cx, %%ds\n"
                     "mov %%cx, %%es\n"
                     : "=a"(ret) : "a"(SYS_GETPID) : "ecx", "edx", "memory");
        exit(ret > 0 ? 7 : 1);
    }
    int status = 0;
    CHECK("syscall with null ds", pid > 0 && wait(&status) == pid && exited_with(status, 7));
#endif
}

static void test_bad_pointers(void) {
    char* kernel = (char*)TEST_KERNEL_ADDR;
    char* unmapped = (char*)TEST_UNMAPPED_ADDR;
    char* page_tables = (char*)TEST_PAGE_TABLE_ADDR;
    char buf[16];

    CHECK("unknown syscall numbers fail", raw_syscall(1000) == -1 && raw_syscall(-1) == -1);
    CHECK("write from kernel memory fails", write(1, kernel, 16) == -1);
    CHECK("write from unmapped memory fails", write(1, unmapped, 16) == -1);
    int fd = open("/logo.txt", O_RDONLY);
    CHECK("read into kernel memory fails", read(fd, kernel, 16) == -1);
    CHECK("read into unmapped memory fails", read(fd, unmapped, 16) == -1);
    CHECK("the fd still works", read(fd, buf, 4) == 4);
    close(fd);
    CHECK("open with a kernel path fails", open(kernel, O_RDONLY) == -1);
    CHECK("open with an unmapped path fails", open(unmapped, O_RDONLY) == -1);
    CHECK("stat into kernel memory fails", stat("/logo.txt", (PSTAT)kernel) == -1);
    CHECK("stat into NULL fails", stat("/logo.txt", NULL) == -1);
    CHECK("getcwd into kernel memory fails", getcwd(kernel, 16) == NULL);
    const char* bad_argv[] = {kernel, NULL};
    CHECK("execv with a kernel argv string fails", execv("/bin/systest", bad_argv) == -1);
    CHECK("execv with a kernel path fails", execv(kernel, bad_argv) == -1);
    CHECK("execv with an unmapped argv fails", execv("/bin/systest", (const char**)unmapped) == -1);

    // a buffer that runs off the end of the heap into unmapped memory
    char* end = sbrk(0);
    char* edge = (char*)(((uintptr_t)end + 4095) & ~(uintptr_t)4095);
    CHECK("write across the end of the heap fails", write(1, edge - 8, 64) == -1);

    int pid = fork();
    if (pid == 0) {
        exit(5);
    }
    CHECK("wait into kernel memory fails", wait((int32_t*)kernel) == -1);
    int status = 0;
    CHECK("the child is still there to reap", wait(&status) == pid && exited_with(status, 5));

    CHECK("reading kernel memory kills", killed_by_touching(kernel, 0));
    CHECK("writing kernel memory kills", killed_by_touching(kernel, 1));
    CHECK("reading the page tables kills", killed_by_touching(page_tables, 0));
}

static void test_names(void) {
    CHECK("15-char name works", create_file("/abcdefghijklmno", "x", 1) == 1);
    CHECK("unlink 15-char name", unlink("/abcdefghijklmno") == 0);
    CHECK("16-char name is rejected", open("/abcdefghijklmnop", O_CREAT | O_RDWR) == -1);
    CHECK("very long name is rejected",
          open("/this_name_is_far_too_long_for_mayos", O_CREAT | O_RDWR) == -1);
}

static void test_dirs(void) {
    STAT st;
    CHECK("mkdir", mkdir("/st_dir") == 0);
    CHECK("stat dir", stat("/st_dir", &st) == 0 && st.st_filetype == FT_DIRECTORY);
    CHECK("file in dir", create_file("/st_dir/f", "hello", 5) == 5);
    CHECK("rmdir non-empty fails", rmdir("/st_dir") == -1);
    CHECK("unlink file in dir", unlink("/st_dir/f") == 0);
    CHECK("rmdir", rmdir("/st_dir") == 0);
    CHECK("stat removed dir fails", stat("/st_dir", &st) == -1);
}

/* read returns 0 at the end of a file */
static void test_read_eof(void) {
    char buf[300];
    int fd = open("/logo.txt", O_RDONLY);
    CHECK("open logo", fd >= 0);
    int n = read(fd, buf, sizeof(buf));
    CHECK("read whole file", n > 0 && n < (int)sizeof(buf));
    CHECK("read at end returns 0", read(fd, buf, sizeof(buf)) == 0);
    close(fd);
}

/* The stack grows as deep as the program goes (up to 8 MB): frames of
 * 1 KB, 200 deep, go well past the pages exec maps. */
static __attribute__((noinline)) int deep(int n) {
    volatile char frame[1024];
    frame[0] = 1;
    frame[sizeof(frame) - 1] = 1;
    return n == 0 ? 0 : deep(n - 1) + frame[0];
}

/* A syscall may write into stack memory the program hasn't touched yet. */
static __attribute__((noinline)) int read_into_new_stack(void) {
    char big[64 * 1024];    // its start is far below anything used so far
    int fd = open("/logo.txt", O_RDONLY);
    int n = read(fd, big, 16);
    close(fd);
    return n;
}

static void test_stack_growth(void) {
    CHECK("the stack grows on demand", deep(200) == 200);
    CHECK("a syscall can use stack the program hasn't touched", read_into_new_stack() == 16);
    CHECK("below the stack's limit is the guard page",
          killed_by_touching((char*)TEST_STACK_LIMIT - 1, 1));
}

/* brk/sbrk move the end of the heap; malloc is built on them */
static void test_brk(void) {
    char* start = sbrk(0);
    CHECK("sbrk(0)", start != (char*)-1);
    CHECK("grow heap", sbrk(10000) == start);
    int i, ok = 1;
    for (i = 0; i < 10000; i++) {
        start[i] = (char)i;     // the new pages must be mapped and writable
    }
    for (i = 0; i < 10000; i++) {
        if (start[i] != (char)i) {
            ok = 0;
        }
    }
    CHECK("new heap memory works", ok);
    CHECK("shrink heap", brk(start) == 0 && sbrk(0) == start);
    CHECK("break below the heap fails", brk((void*)0x1000) == -1 && sbrk(0) == start);
    CHECK("break into the stack fails", brk((void*)TEST_STACK_ADDR) == -1);
}

static void test_malloc_stress(void) {
    char* blocks[200];
    int i, j, ok = 1;
    for (i = 0; i < 200; i++) {
        int size = 1 + (i * 37) % 2000;
        blocks[i] = malloc(size);
        if (blocks[i] == NULL || ((uintptr_t)blocks[i] & 7)) {
            ok = 0;
            break;
        }
        memset(blocks[i], i & 0xff, size);
    }
    CHECK("200 mallocs, 8-byte aligned", ok);
    for (i = 0; ok && i < 200; i++) {
        int size = 1 + (i * 37) % 2000;
        for (j = 0; j < size; j++) {
            if ((unsigned char)blocks[i][j] != (i & 0xff)) {
                ok = 0;
            }
        }
    }
    CHECK("malloc blocks keep their data", ok);
    for (i = 0; i < 200; i += 2) {      // free every other one, then the rest
        free(blocks[i]);
    }
    for (i = 1; i < 200; i += 2) {
        free(blocks[i]);
    }
    char* big = malloc(60000);
    CHECK("large malloc after frees", big != NULL);
    if (big) {
        memset(big, 1, 60000);
        free(big);
    }
    // more memory than the test machines have (but less than malloc's own
    // limit): brk maps pages until memory runs out, then must give them all back
    char* before = sbrk(0);
    CHECK("huge malloc fails cleanly", malloc(0x30000000) == NULL && sbrk(0) == before);
    // sizes whose unit count or sbrk argument would overflow
    CHECK("malloc(0xffffffff) fails", malloc(0xffffffffu) == NULL);
    CHECK("malloc(0xfffffff0) fails", malloc(0xfffffff0u) == NULL && sbrk(0) == before);
    big = malloc(60000);
    CHECK("malloc still works afterwards", big != NULL);
    free(big);
}

static void test_malloc(void) {
    int sizes[] = {1, 15, 16, 17, 100, 500, 1024, 1025, 3000, 9000};
    char* ptrs[10];
    int i, ok = 1;
    for (i = 0; i < 10; i++) {
        ptrs[i] = malloc(sizes[i]);
        if (ptrs[i] == NULL) {
            ok = 0;
            continue;
        }
        memset(ptrs[i], i + 1, sizes[i]);
    }
    for (i = 0; i < 10; i++) {
        int j;
        for (j = 0; ptrs[i] && j < sizes[i]; j++) {
            if (ptrs[i][j] != i + 1) {
                ok = 0;
            }
        }
    }
    CHECK("malloc blocks don't overlap", ok);
    for (i = 0; i < 10; i++) {
        if (ptrs[i]) {
            free(ptrs[i]);
        }
    }
    free(NULL);
    CHECK("free(NULL) is a no-op", 1);
}

static void test_fork_wait(void) {
    int i, ok = 1;
    for (i = 0; i < 10; i++) {
        int pid = fork();
        if (pid == 0) {
            exit(7);
        }
        int status = 0;
        if (pid <= 0 || wait(&status) != pid || !exited_with(status, 7)) {
            ok = 0;
        }
    }
    CHECK("fork + exit + wait, 10 times", ok);
}

static void test_nested_fork(void) {
    int pid = fork();
    if (pid == 0) {
        int grandchild = fork();
        if (grandchild == 0) {
            exit(3);
        }
        int status = 0;
        int got = wait(&status);
        exit(got == grandchild && exited_with(status, 3) ? 5 : 1);
    }
    int status = 0;
    CHECK("fork from a forked process", pid > 0 && wait(&status) == pid && exited_with(status, 5));
}

/* A child freeing inherited heap blocks used to link them into the parent's
 * free list, after which the parent's next free() overwrote a block it was
 * still using. */
static void test_fork_heap(void) {
    char* a = malloc(32);
    char* b = malloc(32);
    int i, ok = 1;
    memset(a, 0x11, 32);
    int pid = fork();
    if (pid == 0) {
        free(a);
        free(b);
        char* c = malloc(32);   // the child's heap must still work
        exit(c != NULL ? 0 : 1);
    }
    int status = 0;
    CHECK("child frees inherited blocks", pid > 0 && wait(&status) == pid && status == 0);
    free(b);
    for (i = 0; i < 32; i++) {
        if (a[i] != 0x11) {
            ok = 0;
        }
    }
    CHECK("parent heap intact after child free", ok);
    free(a);
}

static void test_exec_args(void) {
    int pid = fork();
    if (pid == 0) {
        const char* args[] = {"/bin/systest", "args", "hello", "world", NULL};
        execv("/bin/systest", args);
        exit(99);   // exec failed
    }
    int status = 0;
    CHECK("exec passes argv", pid > 0 && wait(&status) == pid && exited_with(status, 42));
}

static int check_args(int argc, char** argv) {
    return argc == 4 && !strcmp(argv[1], "args") && !strcmp(argv[2], "hello") &&
           !strcmp(argv[3], "world") && argv[4] == NULL ? 42 : 1;
}

/* fork shares pages copy-on-write: each side's writes, its own or the
 * kernel's on its behalf (read() into a shared page), stay its own. */
static int cow_value = 1;
static char cow_buf[64];

static void test_cow(void) {
    char* heap = malloc(64);
    strcpy(heap, "parent");
    int pid = fork();
    if (pid == 0) {
        int saw_parent = cow_value == 1 && !strcmp(heap, "parent");
        cow_value = 2;
        strcpy(heap, "child");
        int own = cow_value == 2 && !strcmp(heap, "child");
        exit(saw_parent && own ? 0 : 1);
    }
    int status = -1;
    CHECK("the child sees the parent's memory and writes its own",
          pid > 0 && wait(&status) == pid && status == 0);
    CHECK("the parent's memory is unchanged", cow_value == 1 && !strcmp(heap, "parent"));

    pid = fork();
    if (pid == 0) {
        // by now the parent has read into cow_buf and changed cow_value
        int i, untouched = cow_value == 1;
        for (i = 0; i < (int)sizeof(cow_buf); i++) {
            untouched = untouched && cow_buf[i] == 0;
        }
        exit(untouched ? 0 : 1);
    }
    int fd = open("/logo.txt", O_RDONLY);
    int n = read(fd, cow_buf, 16);      // the kernel writes a shared page
    close(fd);
    cow_value = 3;
    status = -1;
    CHECK("the kernel's writes into a shared page stay the writer's",
          n == 16 && pid > 0 && wait(&status) == pid && status == 0);
    free(heap);
}

/* Pipes and dup2: what the shell's | < > are built on. */
static void test_pipes(void) {
    int32_t fds[2];
    char buf[64];
    CHECK("pipe", pipe(fds) == 0 && fds[0] >= 0 && fds[1] >= 0);
    CHECK("write to a pipe", write(fds[1], "hello", 5) == 5);
    CHECK("read from it", read(fds[0], buf, sizeof(buf)) == 5 && !memcmp(buf, "hello", 5));
    CHECK("no seeking on a pipe", lseek(fds[0], 0, SEEK_SET) == -1);
    close(fds[1]);
    CHECK("the end once the writer is gone", read(fds[0], buf, sizeof(buf)) == 0);
    close(fds[0]);

    // more than the pipe holds: the writer waits for the reader, in turns
    const int total = 20000;
    pipe(fds);
    int pid = fork();
    if (pid == 0) {
        close(fds[0]);
        char chunk[1000];
        int i;
        for (i = 0; i < 1000; i++) {
            chunk[i] = (char)(i % 251);
        }
        for (i = 0; i < total / 1000; i++) {
            if (write(fds[1], chunk, sizeof(chunk)) != (int)sizeof(chunk)) {
                exit(1);
            }
        }
        exit(0);
    }
    close(fds[1]);
    int got = 0, n, ok = 1, status = -1;
    while ((n = read(fds[0], buf, sizeof(buf))) > 0) {
        int i;
        for (i = 0; i < n; i++) {
            ok = ok && buf[i] == (char)((got + i) % 1000 % 251);
        }
        got += n;
    }
    close(fds[0]);
    CHECK("20 KB through a pipe from a child",
          got == total && ok && pid > 0 && wait(&status) == pid && status == 0);

    // no reader: SIGPIPE, which kills by default; ignored, the write fails
    pipe(fds);
    close(fds[0]);
    pid = fork();
    if (pid == 0) {
        write(fds[1], "x", 1);
        exit(0);
    }
    status = -1;
    CHECK("writing with no reader: SIGPIPE", pid > 0 && wait(&status) == pid && killed_by(status, SIGPIPE));
    signal(SIGPIPE, SIG_IGN);
    CHECK("... ignored, the write fails", write(fds[1], "x", 1) == -1);
    signal(SIGPIPE, SIG_DFL);
    close(fds[1]);

    // a child's stdout into a file
    pid = fork();
    if (pid == 0) {
        int32_t fd = open("/st_out", O_CREAT | O_WRONLY);
        if (fd == -1 || dup2(fd, 1) != 1) {
            exit(1);
        }
        close(fd);
        printf("to the file\n");
        exit(0);
    }
    status = -1;
    wait(&status);
    int32_t fd = open("/st_out", O_RDONLY);
    memset(buf, 0, sizeof(buf));
    n = fd >= 0 ? read(fd, buf, sizeof(buf)) : -1;
    close(fd);
    unlink("/st_out");
    CHECK("dup2 sends stdout to a file", status == 0 && n == 12 && !strcmp(buf, "to the file\n"));
}

/* A shell whose input runs out (a pipe here) runs what it got and exits,
 * instead of reading "nothing" forever. Its output goes to a file, so its
 * prompts stay out of the console. */
static void test_shell_eof(void) {
    int32_t fds[2];
    if (pipe(fds) != 0) {
        CHECK("pipe for the shell", 0);
        return;
    }
    write(fds[1], "pwd\npwd", 7);     // the last line has no newline
    close(fds[1]);
    int pid = fork();
    if (pid == 0) {
        dup2(fds[0], 0);
        close(fds[0]);
        int32_t fd = open("/st_sh", O_CREAT | O_WRONLY);
        dup2(fd, 1);
        close(fd);
        const char* argv[] = {"/bin/sh", NULL};
        execv("/bin/sh", argv);
        exit(1);
    }
    close(fds[0]);
    int status = -1;
    CHECK("sh exits at the end of its input", pid > 0 && wait(&status) == pid && status == 0);
    char out[512];
    memset(out, 0, sizeof(out));
    int32_t fd = open("/st_sh", O_RDONLY);
    int n = fd >= 0 ? read(fd, out, sizeof(out) - 1) : -1;
    close(fd);
    unlink("/st_sh");
    int lines = 0, i;
    for (i = 0; i + 2 < n; i++) {
        lines += out[i] == '\n' && out[i + 1] == '/' && out[i + 2] == '\n';   // pwd's "/"
    }
    CHECK("... after running both lines", lines == 2);
}

/* With every free page taken, fork fails, like a fork that copied would:
 * it mustn't succeed and leave the first write after it without memory. */
static void test_fork_without_memory(void) {
    char* start = sbrk(0);
    while (sbrk(64 * 1024) != (void*)-1) {
    }
    while (sbrk(4096) != (void*)-1) {
    }
    int pid = fork();
    if (pid == 0) {
        exit(0);
    }
    CHECK("fork fails with no memory left", pid == -1);
    if (pid > 0) {
        wait(NULL);
    }
    CHECK("and the memory comes back", brk(start) == 0);
}

/* msleep sleeps at least as long as asked, and sleepers wake in the order
 * of their times. */
static void test_sleep(void) {
    uint32_t start = uptime();
    CHECK("msleep", msleep(30) == 0);
    CHECK("... for at least that long", uptime() - start >= 30);
    CHECK("sleep(0)", sleep(0) == 0);
    int slow = fork();
    if (slow == 0) {
        msleep(80);
        exit(1);
    }
    int fast = fork();
    if (fast == 0) {
        msleep(20);
        exit(2);
    }
    int first = wait(NULL);
    int second = wait(NULL);
    CHECK("sleepers wake when their time comes", fast > 0 && first == fast && second == slow);
}

static void test_user_fault(void) {
    int pid = fork();
    if (pid == 0) {
        volatile int* p = (int*)0;
        *p = 1;     // page fault: the kernel must kill only this process
        exit(0);
    }
    int status = 0;
    CHECK("faulting child is killed by SIGSEGV", pid > 0 && wait(&status) == pid && killed_by(status, SIGSEGV));
}

// --------------------------------------------------------------- signals --

static volatile int caught, caught_count, rounding_in_handler, nested_seen;

static void on_signal(int sig) {
    caught = sig;
    caught_count++;
}

/* Changes the FP rounding mode, which the interrupted code must not see. */
static void on_signal_fp(int sig) {
    caught = sig;
    rounding_in_handler = test_fp_get_rounding();
    test_fp_set_rounding(TEST_ROUND_TO_ZERO);
}

/* Sends itself the signal again: blocked while the handler runs, it comes
 * after the handler returns. */
static void on_signal_nested(int sig) {
    caught_count++;
    if (caught_count == 1) {
        raise(sig);
        nested_seen = caught_count;
    }
}

static int install(int sig, sighandler_t handler, uint32_t flags) {
    struct sigaction act = {handler, 0, flags, NULL};
    return sigaction(sig, &act, NULL);
}

static int wait_for(int pid) {
    int status = -1;
    return pid > 0 && waitpid(pid, &status, 0) == pid ? status : -1;
}

/* For a signal that must reach a child while it is blocked in a syscall:
 * ready_open before the fork; the child calls child_ready just before the
 * syscall, and the parent wait_ready before the kill. The parent then
 * waits 20 ms more, by when the child is surely in its syscall. */
static int32_t ready_fds[2];

static void ready_open(void) {
    pipe(ready_fds);
}

static void child_ready(void) {
    close(ready_fds[0]);
    write(ready_fds[1], "r", 1);
    close(ready_fds[1]);
}

static void wait_ready(void) {
    char c;
    close(ready_fds[1]);
    read(ready_fds[0], &c, 1);  // or 0, if the child is gone
    close(ready_fds[0]);
    msleep(20);
}

/* Handlers: run before kill returns, see their signal, keep the
 * interrupted code's registers and FP state, can be blocked. */
static void test_signal_handlers(void) {
    caught = 0;
    CHECK("sigaction", install(SIGUSR1, on_signal, 0) == 0);
    CHECK("a handler runs for a signal to oneself", raise(SIGUSR1) == 0 && caught == SIGUSR1);

    test_fp_set_rounding(TEST_ROUND_UP);
    install(SIGUSR2, on_signal_fp, 0);
    volatile int canary = 12345;
    raise(SIGUSR2);
    CHECK("a handler starts with the default FP state", caught == SIGUSR2 && rounding_in_handler == 0);
    CHECK("... and the FP state comes back after it", test_fp_get_rounding() == TEST_ROUND_UP);
    CHECK("... so do the registers and stack", canary == 12345);
    test_fp_set_rounding(0);

    sigset_t set, old;
    sigemptyset(&set);
    sigaddset(&set, SIGUSR1);
    caught = 0;
    sigprocmask(SIG_BLOCK, &set, NULL);
    raise(SIGUSR1);
    CHECK("a blocked signal waits", caught == 0);
    sigprocmask(SIG_UNBLOCK, &set, &old);
    CHECK("... until it is unblocked", caught == SIGUSR1 && sigismember(&old, SIGUSR1));

    caught_count = nested_seen = 0;
    install(SIGUSR1, on_signal_nested, 0);
    raise(SIGUSR1);
    CHECK("a signal is blocked in its own handler", nested_seen == 1 && caught_count == 2);

    caught = 0;
    signal(SIGUSR1, SIG_IGN);
    raise(SIGUSR1);
    CHECK("an ignored signal does nothing", caught == 0);
    signal(SIGUSR1, SIG_DFL);
    signal(SIGUSR2, SIG_DFL);

    CHECK("SIGKILL can't be caught", install(SIGKILL, on_signal, 0) == -1);
    CHECK("SIGSTOP can't be ignored", signal(SIGSTOP, SIG_IGN) == SIG_ERR);
    sigfillset(&set);
    sigprocmask(SIG_SETMASK, &set, &old);
    sigprocmask(SIG_SETMASK, &old, &set);
    CHECK("SIGKILL and SIGSTOP can't be blocked",
          !sigismember(&set, SIGKILL) && !sigismember(&set, SIGSTOP) && sigismember(&set, SIGINT));
    CHECK("kill checks the signal", kill(getpid(), NSIG) == -1 && kill(getpid(), 0) == 0);
    CHECK("kill checks the process", kill(1000, SIGTERM) == -1);
}

/* What signals do by default, and to a process blocked in a syscall. */
static void test_signal_processes(void) {
    int pid = fork();
    if (pid == 0) {
        pause();
        exit(1);
    }
    kill(pid, SIGTERM);
    CHECK("SIGTERM kills by default", killed_by(wait_for(pid), SIGTERM));

    ready_open();
    pid = fork();
    if (pid == 0) {
        sigset_t all;
        sigfillset(&all);
        sigprocmask(SIG_BLOCK, &all, NULL);
        signal(SIGTERM, SIG_IGN);
        child_ready();
        pause();
        exit(1);
    }
    wait_ready();
    kill(pid, SIGTERM);     // ignored
    kill(pid, SIGKILL);
    CHECK("SIGKILL kills whatever is blocked", killed_by(wait_for(pid), SIGKILL));

    // a read a handler interrupts fails, unless the handler has SA_RESTART
    int flags;
    signal(SIGPIPE, SIG_IGN);   // the first child is gone by the time we write
    for (flags = 0; flags <= 1; flags++) {
        int32_t fds[2];
        char c = 0;
        pipe(fds);
        ready_open();
        pid = fork();
        if (pid == 0) {
            install(SIGUSR1, on_signal, flags ? SA_RESTART : 0);
            close(fds[1]);
            child_ready();
            int n = read(fds[0], &c, 1);
            exit(caught == SIGUSR1 && (flags ? n == 1 && c == 'z' : n == -1) ? 0 : 1);
        }
        close(fds[0]);
        wait_ready();       // it's waiting in read now
        kill(pid, SIGUSR1);
        msleep(20);
        write(fds[1], "z", 1);
        close(fds[1]);
        CHECK(flags ? "SA_RESTART restarts an interrupted read" : "a handler interrupts a read",
              exited_with(wait_for(pid), 0));
    }
    signal(SIGPIPE, SIG_DFL);

    ready_open();
    pid = fork();
    if (pid == 0) {
        install(SIGUSR1, on_signal, 0);
        alarm(3);           // if a signal came too early, pause would never end
        child_ready();
        uint32_t left = msleep(5000);
        int paused = pause();
        exit(left > 0 && left < 5000 && paused == -1 ? 0 : 1);
    }
    wait_ready();
    kill(pid, SIGUSR1);     // ends the sleep
    msleep(20);
    kill(pid, SIGUSR1);     // ends the pause
    CHECK("a signal ends msleep early and pause", exited_with(wait_for(pid), 0));

    // stopped and continued: pause carries on as if nothing happened
    ready_open();
    pid = fork();
    if (pid == 0) {
        child_ready();
        pause();
        exit(3);
    }
    int status = -1;
    wait_ready();           // in pause by now: the stop interrupts it
    kill(pid, SIGSTOP);
    CHECK("waitpid reports a stopped child",
          waitpid(pid, &status, WUNTRACED) == pid && WIFSTOPPED(status) && WSTOPSIG(status) == SIGSTOP);
    CHECK("... once", waitpid(pid, &status, WUNTRACED | WNOHANG) == 0);
    kill(pid, SIGCONT);
    msleep(20);
    CHECK("SIGCONT continues it", waitpid(pid, &status, WNOHANG) == 0);
    kill(pid, SIGTERM);
    CHECK("... still in pause", killed_by(wait_for(pid), SIGTERM));

    // a stop pauses msleep, which sleeps the rest once continued
    ready_open();
    pid = fork();
    if (pid == 0) {
        uint32_t start = uptime();
        child_ready();
        int32_t left = msleep(200);
        exit(left == 0 && uptime() - start >= 200 ? 0 : 1);
    }
    wait_ready();
    kill(pid, SIGSTOP);
    waitpid(pid, &status, WUNTRACED);
    kill(pid, SIGCONT);
    CHECK("msleep goes on after a stop", exited_with(wait_for(pid), 0));

    caught = 0;
    signal(SIGCHLD, on_signal);
    pid = fork();
    if (pid == 0) {
        exit(0);
    }
    CHECK("SIGCHLD when a child exits", exited_with(wait_for(pid), 0) && caught == SIGCHLD);
    install(SIGCHLD, on_signal, 0);     // no SA_RESTART
    pid = fork();
    if (pid == 0) {
        msleep(20);         // the parent waits by then
        exit(5);
    }
    CHECK("... which doesn't make waitpid miss the child", exited_with(wait_for(pid), 5));
    signal(SIGCHLD, SIG_DFL);

    pid = fork();
    if (pid == 0) {
        signal(SIGUSR1, on_signal);
        signal(SIGUSR2, SIG_IGN);
        const char* argv[] = {"/bin/systest", "sigexec", NULL};
        execv("/bin/systest", argv);
        exit(1);
    }
    CHECK("exec resets handlers, keeps ignored signals", exited_with(wait_for(pid), 42));
}

static void forged_target(void) {
    exit(9);
}

static void forged_privileged_target(void) {
    test_privileged_insn();
    exit(9);
}

static char forged_stack[4096] __attribute__((aligned(16)));

/* sigreturn takes from the frame only what a program may set itself. */
static void test_sigreturn(void) {
    static struct test_sigframe frame;
    uintptr_t sp = (uintptr_t)forged_stack + sizeof(forged_stack) - 16;
    int pid = fork();
    if (pid == 0) {
        test_forged_sigreturn(&frame, forged_target, sp, 0, SYS_SIGRETURN);
    }
    CHECK("sigreturn resumes where the frame says", exited_with(wait_for(pid), 9));
    pid = fork();
    if (pid == 0) {
        test_forged_sigreturn(&frame, forged_privileged_target, sp, 1, SYS_SIGRETURN);
    }
    int status = wait_for(pid);
    CHECK("... but never with kernel privileges", WIFSIGNALED(status) && !exited_with(status, 9));
    pid = fork();
    if (pid == 0) {
        test_sigreturn_bad_stack(SYS_SIGRETURN);
    }
    CHECK("sigreturn with no frame kills only the caller", killed_by(wait_for(pid), SIGSEGV));
}

static void test_alarm(void) {
    caught = 0;
    signal(SIGALRM, on_signal);
    CHECK("alarm", alarm(5) == 0);
    uint32_t left = alarm(1);
    CHECK("a new alarm returns the old one's seconds", left >= 4 && left <= 5);
    CHECK("pause returns after the handler", pause() == -1 && caught == SIGALRM);
    CHECK("alarm(0) cancels", alarm(0) == 0);
    signal(SIGALRM, SIG_DFL);
}

/* Process groups, and what they do with the console. */
static void test_process_groups(void) {
    int status = -1;
    int pid = fork();
    if (pid == 0) {
        exit(getpgrp() == getpgid(getppid()) ? 0 : 1);
    }
    CHECK("a child is in its parent's group", exited_with(wait_for(pid), 0));
    CHECK("setpgid only moves the caller and its children", setpgid(1, getpgrp()) == -1);
    CHECK("... into a group that exists", setpgid(0, 1000) == -1);

    // a group of two, signalled together
    int first = fork();
    if (first == 0) {
        setpgid(0, 0);
        pause();
        exit(1);
    }
    setpgid(first, first);  // both sides: whichever runs first, it's done
    int second = fork();
    if (second == 0) {
        setpgid(0, first);
        pause();
        exit(1);
    }
    setpgid(second, first);
    CHECK("getpgid", getpgid(second) == first && getpgid(0) == getpgrp());
    CHECK("waitpid(0) waits only for the caller's group", waitpid(0, &status, WNOHANG) == -1);
    msleep(20);
    CHECK("kill(-pgid)", kill(-first, SIGTERM) == 0);
    CHECK("... reaches all of the group",
          waitpid(-first, &status, 0) > 0 && killed_by(status, SIGTERM)
          && waitpid(-first, &status, 0) > 0 && killed_by(status, SIGTERM));
    CHECK("... and the group is gone", kill(-first, 0) == -1);

    // a group outlives its first process, and so does its id
    first = fork();
    if (first == 0) {
        setpgid(0, 0);
        exit(0);
    }
    setpgid(first, first);
    second = fork();
    if (second == 0) {
        setpgid(0, first);
        pause();
        exit(1);
    }
    setpgid(second, first);
    wait_for(first);
    pid = fork();
    if (pid == 0) {
        exit(0);
    }
    CHECK("a group's id isn't a new process's pid", pid != first);
    wait_for(pid);
    kill(second, SIGKILL);
    wait_for(second);

    pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        caught = 0;
        signal(SIGUSR1, on_signal);
        kill(0, SIGUSR1);
        exit(caught == SIGUSR1 ? 0 : 1);
    }
    CHECK("kill(0) signals the caller's group", exited_with(wait_for(pid), 0));

    int32_t fds[2];
    pipe(fds);
    CHECK("tcgetpgrp and tcsetpgrp only on the console",
          tcgetpgrp(fds[0]) == -1 && tcsetpgrp(fds[0], getpgrp()) == -1);
    close(fds[0]);
    close(fds[1]);

    if (tcgetpgrp(0) != getpgrp()) {
        return;     // stdin isn't the console, or we're in the background
    }
    CHECK("tcsetpgrp needs a group that exists", tcsetpgrp(0, 1000) == -1);
    pid = fork();
    if (pid == 0) {
        setpgid(0, 0);      // not the console's group any more
        alarm(2);           // if the read did wait for a key
        char c;
        read(0, &c, 1);
        exit(1);
    }
    setpgid(pid, pid);
    CHECK("reading the console from the background stops the group",
          waitpid(pid, &status, WUNTRACED) == pid && WIFSTOPPED(status)
          && WSTOPSIG(status) == SIGTTIN);
    kill(pid, SIGKILL);
    wait_for(pid);
    pid = fork();
    if (pid == 0) {
        setpgid(0, 0);
        signal(SIGTTIN, SIG_IGN);
        alarm(2);
        char c;
        exit(read(0, &c, 1) == -1 ? 0 : 1);
    }
    CHECK("... or fails if SIGTTIN is ignored", exited_with(wait_for(pid), 0));
}

static void test_signals(void) {
    test_signal_handlers();
    test_signal_processes();
    test_sigreturn();
    test_alarm();
    test_process_groups();
}

/* Some floating-point work; the same code gives the same bits every time.
 * Not inlined, so both callers really run the same instructions. */
static __attribute__((noinline)) double fp_work(double seed, int n) {
    double x = seed, acc = 0;
    int i;
    for (i = 0; i < n; i++) {
        x = x * 1.0000001 + 0.5;
        acc += x / (i + 1);
    }
    return acc;
}

/* FP state is per process: fork copies it, exec resets it, and it
 * survives another process changing its own. The parent blocks in wait(),
 * so the child surely runs in between. */
static void test_fp_state(void) {
    test_fp_set_rounding(TEST_ROUND_TO_ZERO);
    int pid = fork();
    if (pid == 0) {
        int inherited = test_fp_get_rounding() == TEST_ROUND_TO_ZERO;
        test_fp_set_rounding(TEST_ROUND_UP);
        fp_work(3.0, 1000);
        exit(inherited ? 0 : 1);
    }
    int status = -1;
    CHECK("fork copies the FP state", pid > 0 && wait(&status) == pid && status == 0);
    CHECK("FP state survives another process", test_fp_get_rounding() == TEST_ROUND_TO_ZERO);
    test_fp_set_rounding(0);

    pid = fork();
    if (pid == 0) {
        test_fp_set_rounding(TEST_ROUND_TO_ZERO);
        const char* argv[] = {"/bin/systest", "fpreset", NULL};
        execv("/bin/systest", argv);
        exit(1);
    }
    CHECK("exec resets the FP state", pid > 0 && wait(&status) == pid && exited_with(status, 42));
}

/* Floating point works, and a program's FP registers survive the timer
 * switching to another process that uses them too, if the two loops are
 * long enough to be preempted (that depends on the emulator's speed). */
static void test_fp(void) {
    volatile double a = 1.5;
    CHECK("floating point works", a * 2.0 == 3.0);
    test_fp_state();

    const int n = 1000000;
    double want_parent = fp_work(1.0, n);
    double want_child = fp_work(2.0, n);
    int pid = fork();
    if (pid == 0) {
        exit(fp_work(2.0, n) == want_child ? 0 : 1);
    }
    double got = fp_work(1.0, n);
    int status = -1;
    CHECK("parent's FP registers survive switches", got == want_parent);
    CHECK("child's FP registers survive switches",
          pid > 0 && wait(&status) == pid && status == 0);
}

/* snprintf never writes past the buffer, and says how long the output
 * would have been. */
static void test_format(void) {
    char small[8];
    memset(small, 'z', sizeof(small));
    int n = snprintf(small, sizeof(small), "%s", "abcdefghijkl");
    CHECK("snprintf cuts output short", n == 12 && !strcmp(small, "abcdefg"));
    char guard[4] = {'a', 'b', 'c', 'd'};
    n = snprintf(guard, 1, "%d", 12345);
    CHECK("snprintf with room for the NUL only", n == 5 && guard[0] == 0 && guard[1] == 'b');
    char buf[64];
    snprintf(buf, sizeof(buf), "%d|%x|%c|%s|%%", -2147483647 - 1, 255u, 'q', (char*)NULL);
    CHECK("snprintf formats", !strcmp(buf, "-2147483648|ff|q|(null)|%"));
}

static void test_large_stdout_write(void) {
    char buf[1300];
    int i;
    for (i = 0; i < 1300; i++) {
        buf[i] = (i % 65 == 64) ? '\n' : '.';
    }
    buf[1299] = '\n';
    CHECK("1300-byte write to stdout", (int)write(1, buf, 1300) == 1300);
}

static void test_dirfill(void) {
    char name[24];
    int i, ok = 1;
    const int count = 260;  // 12 direct blocks hold 250 entries besides . and ..
    CHECK("mkdir fill dir", mkdir("/st_fill") == 0);
    for (i = 0; i < count && ok; i++) {
        snprintf(name, sizeof(name), "/st_fill/f%d", i);
        if (create_file(name, "", 0) != 0) {
            printf("create %s failed\n", name);
            ok = 0;
        }
    }
    CHECK("create 260 files", ok);
    for (i = 0; i < count && ok; i++) {
        snprintf(name, sizeof(name), "/st_fill/f%d", i);
        if (unlink(name) != 0) {
            printf("unlink %s failed\n", name);
            ok = 0;
        }
    }
    CHECK("unlink 260 files", ok);
    CHECK("rmdir fill dir", rmdir("/st_fill") == 0);
}

static int report(void) {
    printf("systest done: %d passed, %d failed\n", passed, failed);
    return failed;
}

static void process_tests(void) {
    test_cow();
    test_pipes();
    test_shell_eof();
    test_fork_without_memory();
    test_fork_wait();
    test_nested_fork();
    test_fork_heap();
    test_exec_args();
    test_user_fault();
    test_sleep();
    test_signals();
}

int main(int argc, char** argv) {
    if (argc >= 2 && !strcmp(argv[1], "args")) {
        return check_args(argc, argv);
    }
    if (argc >= 2 && !strcmp(argv[1], "sigexec")) {
        struct sigaction usr1, usr2;
        sigaction(SIGUSR1, NULL, &usr1);
        sigaction(SIGUSR2, NULL, &usr2);
        return usr1.sa_handler == SIG_DFL && usr2.sa_handler == SIG_IGN ? 42 : 1;
    }
    if (argc >= 2 && !strcmp(argv[1], "spin")) {
        printf("spinning\n");
        volatile uint32_t n = 0;
        while (1) {
            n++;
        }
    }
    if (argc >= 2 && !strcmp(argv[1], "fpreset")) {
        return test_fp_get_rounding() == 0 ? 42 : 1;
    }
    if (argc >= 2 && !strcmp(argv[1], "dirfill")) {
        test_dirfill();
        return report();
    }
    if (argc >= 2 && !strcmp(argv[1], "proc")) {
        process_tests();
        return report();
    }
    if (argc >= 2 && !strcmp(argv[1], "fault")) {
        volatile int* p = (int*)0;
        *p = 1;
        printf("systest: still alive after a NULL write\n");
        return 1;
    }

    CHECK("getpid", getpid() > 0);
    test_bss();
    test_malloc();
    test_brk();
    test_malloc_stress();
    test_read_eof();
    test_file_roundtrip(100);
    test_file_roundtrip(512);
    test_file_roundtrip(1500);
    test_file_roundtrip(8000);      // needs the indirect block
    test_big_file();
    test_append_at_block_boundary();
    test_overwrite_and_seek();
    test_fork_shared_fd();
    test_bad_pointers();
    test_stack_growth();
    test_null_segment_syscall();
    CHECK("wait without children returns -1", wait(NULL) == -1);
    test_dir_handles();
    test_write_deny();
    test_names();
    CHECK("relative path is rejected", open("st_rel", O_CREAT | O_RDWR) == -1);
    CHECK("unlink / is rejected", unlink("/") == -1 && unlink("/..") == -1);
    CHECK("bad open flags are rejected", open("/logo.txt", 0x80) == -1);
    test_dirs();
    process_tests();
    test_fp();
    test_format();
    test_large_stdout_write();
    return report();
}
