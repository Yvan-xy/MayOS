#include <fs/fs.h>
#include <system.h>
#include <lib/exec.h>
#include <lib/debug.h>
#include <lib/printk.h>
#include <kernel/exit.h>
#include <kernel/memory.h>
#include <kernel/process.h>
#include <lib/user/syscall.h>

#define PG_SIZE         4096
#define USER_STACK_TOP  0xc0000000
#define MAX_PHNUM       64          // program headers we accept
#define MAX_EXEC_ARGS   16          // matches the shell's MAX_ARG_NR
#define MAX_ARG_BYTES   2048        // argv strings + pointers, in the stack page

#define ET_EXEC         2
#define EM_386          3

extern void intr_exit(void);

/* ELF magic, 32-bit class, little endian, current version. */
static const char ELF_IDENT[7] = {0x7f, 'E', 'L', 'F', 1, 1, 1};

static bool elf_header_ok(const Elf32_Ehdr* h) {
    return memcmp(h->e_ident, ELF_IDENT, sizeof(ELF_IDENT)) == 0
           && h->e_type == ET_EXEC
           && h->e_machine == EM_386
           && h->e_version == 1
           && h->e_phnum <= MAX_PHNUM
           && h->e_phentsize == sizeof(Elf32_Phdr);
}

/* A loadable segment must fit in user space below the stack page. */
static bool segment_ok(const Elf32_Phdr* ph) {
    uint32_t end = ph->p_vaddr + ph->p_memsz;
    return ph->p_filesz <= ph->p_memsz
           && ph->p_vaddr >= USER_VADDR_START
           && end >= ph->p_vaddr                    // no overflow
           && end <= USER_STACK3_VADDR;
}

/* Unmap and free every user page except the stack page. */
static void release_old_image(struct task_struct* cur) {
    bitmap* bm = &cur->userprog_vaddr.vaddr_bitmap;
    uint32_t total = bm->bitmap_bytes_len * 8;
    uint32_t bit = 0;
    while (bit < total) {
        if (bit % 8 == 0 && bm->bits[bit / 8] == 0) {
            bit += 8;
            continue;
        }
        uint32_t vaddr = cur->userprog_vaddr.vaddr_start + bit * PG_SIZE;
        if (bitmap_scan_test(bm, bit) && vaddr != USER_STACK3_VADDR) {
            mfree_page(PF_USER, (void*)vaddr, 1);
        }
        bit++;
    }
}

/* Map [p_vaddr, p_vaddr + p_memsz) and fill it: p_filesz bytes from the
 * file, then zeros (.bss). */
static bool segment_load(int32_t fd, const Elf32_Phdr* ph) {
    uint32_t page = ph->p_vaddr & 0xfffff000;
    uint32_t end = ph->p_vaddr + ph->p_memsz;
    for (; page < end; page += PG_SIZE) {
        uint32_t* pde = pde_ptr(page);
        /* only look at the PTE once its page table is known to exist */
        if (!(*pde & 0x00000001) || !(*pte_ptr(page) & 0x00000001)) {
            if (get_a_page(PF_USER, page) == NULL) {    // zeroed
                return false;
            }
        }
    }

    /* A page shared with the previous segment is already mapped. */
    memset((void*)ph->p_vaddr, 0, ph->p_memsz);
    if (ph->p_filesz == 0) {
        return true;
    }
    if (sys_lseek(fd, ph->p_offset, SEEK_SET) != (int32_t)ph->p_offset) {
        return false;
    }
    return sys_read(fd, (void*)ph->p_vaddr, ph->p_filesz) == (int32_t)ph->p_filesz;
}

#define LOAD_REJECTED   -1      // nothing changed, the caller can carry on
#define LOAD_BROKEN     -2      // the old image is gone, the process can't continue

/* Replace the current process's image with the ELF file at pathname.
 * Everything is checked before the old image is touched.
 * Returns the entry point, LOAD_REJECTED or LOAD_BROKEN. */
static int32_t load(const char* pathname) {
    Elf32_Ehdr elf_header;
    Elf32_Phdr* phdrs = NULL;
    int32_t ret = LOAD_REJECTED;
    uint32_t i;

    int32_t fd = sys_open(pathname, O_RDONLY);
    if (fd == -1) {
        return LOAD_REJECTED;
    }

    if (sys_read(fd, &elf_header, sizeof(Elf32_Ehdr)) != sizeof(Elf32_Ehdr)
            || !elf_header_ok(&elf_header)) {
        printk("exec: %s is not an executable\n", pathname);
        goto out;
    }

    /* Read and check all program headers first. */
    uint32_t ph_bytes = elf_header.e_phnum * sizeof(Elf32_Phdr);
    phdrs = kmalloc(ph_bytes > 0 ? ph_bytes : 1);
    if (phdrs == NULL) {
        goto out;
    }
    if (ph_bytes > 0
            && (sys_lseek(fd, elf_header.e_phoff, SEEK_SET) != (int32_t)elf_header.e_phoff
                || sys_read(fd, phdrs, ph_bytes) != (int32_t)ph_bytes)) {
        printk("exec: %s: can't read program headers\n", pathname);
        goto out;
    }
    uint32_t heap_start = USER_VADDR_START;
    for (i = 0; i < elf_header.e_phnum; i++) {
        if (phdrs[i].p_type != PT_LOAD) {
            continue;
        }
        if (!segment_ok(&phdrs[i])) {
            printk("exec: %s: bad segment at 0x%x\n", pathname, phdrs[i].p_vaddr);
            goto out;
        }
        uint32_t seg_end = phdrs[i].p_vaddr + phdrs[i].p_memsz;
        if (seg_end > heap_start) {
            heap_start = seg_end;
        }
    }

    /* Point of no return: replace the image. */
    struct task_struct* cur = running_thread();
    ret = LOAD_BROKEN;
    release_old_image(cur);

    /* The old heap went with the old image. Set up the new one right away,
     * on the first page after the last segment: reading the file below may
     * sys_malloc buffers in this process's heap, which must neither use the
     * old free lists nor land where a segment is about to be loaded. */
    cur->heap_start = DIV_ROUND_UP(heap_start, PG_SIZE) * PG_SIZE;
    block_desc_init(cur->u_block_desc);

    for (i = 0; i < elf_header.e_phnum; i++) {
        if (phdrs[i].p_type == PT_LOAD && !segment_load(fd, &phdrs[i])) {
            printk("exec: %s: can't load segment at 0x%x\n", pathname, phdrs[i].p_vaddr);
            goto out;
        }
    }
    ret = elf_header.e_entry;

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
    uint32_t array_bytes = (argc + 1) * sizeof(uint32_t);
    uint32_t size = DIV_ROUND_UP(array_bytes + str_bytes, 16) * 16;
    if (size > MAX_ARG_BYTES) {
        return -1;
    }

    uint32_t user_base = USER_STACK_TOP - size;
    uint32_t* uargv = (uint32_t*)kbuf;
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

    int32_t entry_point = load(kpath);
    kfree(kpath);
    if (entry_point == LOAD_REJECTED) {
        kfree(kbuf);
        return -1;
    }
    if (entry_point == LOAD_BROKEN) {
        kfree(kbuf);
        sys_exit(-1);
    }

    struct task_struct* cur = running_thread();
    strcpy(cur->name, name);

    /* Fresh stack: zero the stack page and put argv at its top. */
    if (!(*pde_ptr(USER_STACK3_VADDR) & 0x00000001)
            || !(*pte_ptr(USER_STACK3_VADDR) & 0x00000001)) {
        if (get_a_page(PF_USER, USER_STACK3_VADDR) == NULL) {
            kfree(kbuf);
            sys_exit(-1);
        }
    }
    memset((void*)USER_STACK3_VADDR, 0, PG_SIZE);
    uint32_t user_argv = USER_STACK_TOP - args_size;
    memcpy((void*)user_argv, kbuf, args_size);
    kfree(kbuf);

    /* Return to user mode at the entry point. crt0 (src/user/start.s)
     * passes ebx/ecx to main as argv/argc. */
    struct regs* intr_0_stack = (struct regs*)((uint32_t)cur + PG_SIZE - sizeof(struct regs));
    intr_0_stack->eax = intr_0_stack->edx = 0;
    intr_0_stack->esi = intr_0_stack->edi = intr_0_stack->ebp = 0;
    intr_0_stack->ebx = user_argv;
    intr_0_stack->ecx = argc;
    intr_0_stack->eip = entry_point;
    intr_0_stack->useresp = user_argv;

    __asm__ __volatile__ ("movl %0, %%esp; jmp intr_exit" : : "g" (intr_0_stack) : "memory");
    return 0;
}

bool is_elf(char *pathname) {
    Elf32_Ehdr elf_header;
    memset(&elf_header, 0, sizeof(Elf32_Ehdr));

    int32_t fd = open(pathname, O_RDONLY);
    if (fd == -1) {
        return false;
    }

    /* Read ELF Header */
    int32_t size = read(fd, &elf_header, sizeof(Elf32_Ehdr));
    close(fd);
    return size == sizeof(Elf32_Ehdr) && elf_header_ok(&elf_header);
}
