#include <fs/fs.h>
#include <system.h>
#include <lib/exec.h>
#include <lib/debug.h>
#include <lib/printk.h>
#include <kernel/exit.h>
#include <kernel/memory.h>
#include <kernel/process.h>
#include <kernel/interrupt.h>

#define MAX_PHNUM       64          // program headers we accept

#define ET_EXEC         2

/* ELF magic, the arch's class, little endian, current version. */
static const char ELF_IDENT[7] = {0x7f, 'E', 'L', 'F', ELF_CLASS, 1, 1};

static bool elf_header_ok(const Elf_Ehdr* h) {
    return memcmp(h->e_ident, ELF_IDENT, sizeof(ELF_IDENT)) == 0
           && h->e_type == ET_EXEC
           && h->e_machine == ELF_MACHINE
           && h->e_version == 1
           && h->e_phnum <= MAX_PHNUM
           && h->e_phentsize == sizeof(Elf_Phdr);
}

/* A loadable segment must fit in user space below the heap's limit. */
static bool segment_ok(const Elf_Phdr* ph) {
    uintptr_t end = ph->p_vaddr + ph->p_memsz;
    if (ph->p_vaddr >= USER_SPACE_END || ph->p_memsz >= USER_SPACE_END) {
        return false;   // also keeps the 64-bit fields within uintptr_t
    }
    return ph->p_filesz <= ph->p_memsz
           && ph->p_vaddr >= USER_VADDR_START
           && end >= ph->p_vaddr                    // no overflow
           && end <= USER_HEAP_LIMIT;      // below the stack's growth zone and its guard
}

/* Map [p_vaddr, p_vaddr + p_memsz) and fill it: p_filesz bytes from the
 * file, then zeros (.bss). */
static bool segment_load(int32_t fd, const Elf_Phdr* ph) {
    struct task_struct* cur = running_thread();
    uintptr_t page = ph->p_vaddr & ~(uintptr_t)(PG_SIZE - 1);
    uintptr_t end = ph->p_vaddr + ph->p_memsz;
    for (; page < end; page += PG_SIZE) {
        // a page shared with the previous segment is already mapped
        if (!user_page_present(cur, page) && !user_page_add(cur, page)) {
            return false;
        }
    }

    memset((void*)(uintptr_t)ph->p_vaddr, 0, ph->p_memsz);
    if (ph->p_filesz == 0) {
        return true;
    }
    if (ph->p_offset > 0x7fffffff
            || sys_lseek(fd, ph->p_offset, SEEK_SET) != (int32_t)ph->p_offset) {
        return false;
    }
    if (sys_read(fd, (void*)(uintptr_t)ph->p_vaddr, ph->p_filesz) != (int32_t)ph->p_filesz) {
        return false;
    }
    arch_sync_icache((void*)(uintptr_t)ph->p_vaddr, ph->p_filesz);
    return true;
}

#define LOAD_REJECTED   -1      // nothing changed, the caller can carry on
#define LOAD_BROKEN     -2      // the old image is gone, the process can't continue

/* Replace the current process's image with the ELF file at pathname.
 * Everything is checked before the old image is touched.
 * Returns the entry point, LOAD_REJECTED or LOAD_BROKEN. */
static intptr_t load(const char* pathname) {
    Elf_Ehdr elf_header;
    Elf_Phdr* phdrs = NULL;
    intptr_t ret = LOAD_REJECTED;
    uint32_t i;

    int32_t fd = sys_open(pathname, O_RDONLY);
    if (fd == -1) {
        return LOAD_REJECTED;
    }

    if (sys_read(fd, &elf_header, sizeof(Elf_Ehdr)) != sizeof(Elf_Ehdr)
            || !elf_header_ok(&elf_header)) {
        printk("exec: %s is not an executable\n", pathname);
        goto out;
    }

    /* Read and check all program headers first. */
    uint32_t ph_bytes = elf_header.e_phnum * sizeof(Elf_Phdr);
    phdrs = kmalloc(ph_bytes > 0 ? ph_bytes : 1);
    if (phdrs == NULL) {
        goto out;
    }
    if (ph_bytes > 0
            && (elf_header.e_phoff > 0x7fffffff
                || sys_lseek(fd, elf_header.e_phoff, SEEK_SET) != (int32_t)elf_header.e_phoff
                || sys_read(fd, phdrs, ph_bytes) != (int32_t)ph_bytes)) {
        printk("exec: %s: can't read program headers\n", pathname);
        goto out;
    }
    uintptr_t heap_start = USER_VADDR_START;
    for (i = 0; i < elf_header.e_phnum; i++) {
        if (phdrs[i].p_type != PT_LOAD) {
            continue;
        }
        if (!segment_ok(&phdrs[i])) {
            printk("exec: %s: bad segment at %p\n", pathname, (void*)(uintptr_t)phdrs[i].p_vaddr);
            goto out;
        }
        uintptr_t seg_end = phdrs[i].p_vaddr + phdrs[i].p_memsz;
        if (seg_end > heap_start) {
            heap_start = seg_end;
        }
    }

    /* Point of no return: replace the image. */
    struct task_struct* cur = running_thread();
    ret = LOAD_BROKEN;
    user_pages_release(cur);   // the stack too: it may be shared since a fork

    /* The old heap went with the old image. The new one starts, empty, on
     * the first page after the last segment (see sys_brk). */
    cur->heap_start = DIV_ROUND_UP(heap_start, PG_SIZE) * PG_SIZE;
    cur->brk = cur->heap_start;

    for (i = 0; i < elf_header.e_phnum; i++) {
        if (phdrs[i].p_type == PT_LOAD && !segment_load(fd, &phdrs[i])) {
            printk("exec: %s: can't load segment at %p\n", pathname, (void*)(uintptr_t)phdrs[i].p_vaddr);
            goto out;
        }
    }
    ret = (intptr_t)elf_header.e_entry;

out:
    kfree(phdrs);
    sys_close(fd);
    return ret;
}

/* Lay out argv for the new program: the pointer array followed by the
 * strings, in a kernel buffer, with pointers already relative to where the
 * buffer will sit at the top of the user stack. Returns the size (a
 * multiple of 16), or -1 if the arguments don't fit. */
static int32_t build_args(const char* argv[], uint32_t argc, char* kbuf) {
    uint32_t i, str_bytes = 0;
    for (i = 0; i < argc; i++) {
        str_bytes += strlen(argv[i]) + 1;
    }
    uint32_t array_bytes = (argc + 1) * sizeof(uintptr_t);
    uint32_t size = DIV_ROUND_UP(array_bytes + str_bytes, 16) * 16;
    if (size > MAX_ARG_BYTES) {
        return -1;
    }

    uintptr_t user_base = USER_STACK_TOP - size;
    uintptr_t* uargv = (uintptr_t*)kbuf;
    char* p = kbuf + array_bytes;
    for (i = 0; i < argc; i++) {
        uint32_t len = strlen(argv[i]) + 1;
        memcpy(p, argv[i], len);
        uargv[i] = user_base + (p - kbuf);
        p += len;
    }
    uargv[argc] = 0;
    return size;
}

int32_t sys_execv(const char* path, const char* argv[]) {
    uint32_t argc = 0;
    while (argv[argc] != NULL) {
        if (++argc > MAX_EXEC_ARGS) {
            return -1;
        }
    }

    /* Copy what we need out of the old image before loading overwrites it:
     * argv and path usually live there (load prints the path on errors
     * after the old image is gone). */
    if (strlen(path) >= MAX_PATH_LEN) {
        return -1;
    }
    char* kpath = kmalloc(MAX_PATH_LEN);
    char* kbuf = kmalloc(MAX_ARG_BYTES);
    if (kpath == NULL || kbuf == NULL) {
        kfree(kpath);
        kfree(kbuf);
        return -1;
    }
    strcpy(kpath, (char*)path);
    int32_t args_size = build_args(argv, argc, kbuf);
    if (args_size == -1) {
        kfree(kpath);
        kfree(kbuf);
        return -1;
    }
    char name[TASK_NAME_LEN];
    const char* base = strrchr(kpath, '/') ? strrchr(kpath, '/') + 1 : kpath;
    uint32_t name_len = strlen(base) < TASK_NAME_LEN - 1 ? strlen(base) : TASK_NAME_LEN - 1;
    memcpy(name, base, name_len);
    name[name_len] = 0;

    intptr_t entry_point = load(kpath);
    kfree(kpath);
    if (entry_point == LOAD_REJECTED) {
        kfree(kbuf);
        return -1;
    }
    if (entry_point == LOAD_BROKEN) {
        kfree(kbuf);
        exit_process(EXIT_SIGNALED(SIGKILL));    // the old program is gone
    }

    struct task_struct* cur = running_thread();
    strcpy(cur->name, name);
    signal_exec(cur);

    /* Fresh stack: map and zero it, and put argv at its top. */
    uintptr_t page;
    for (page = USER_STACK_BOTTOM; page < USER_STACK_TOP; page += PG_SIZE) {
        if (!user_page_present(cur, page) && !user_page_add(cur, page)) {
            kfree(kbuf);
            exit_process(EXIT_SIGNALED(SIGKILL));
        }
    }
    memset((void*)USER_STACK_BOTTOM, 0, USER_STACK_TOP - USER_STACK_BOTTOM);
    uintptr_t user_argv = USER_STACK_TOP - args_size;
    memcpy((void*)user_argv, kbuf, args_size);
    kfree(kbuf);

    // the stack starts right below argv
    arch_return_to_user(cur, (uintptr_t)entry_point, user_argv, argc, user_argv);
}
