/* Physical memory and kernel allocation.
 *
 * The arch's boot code maps all usable RAM into the kernel half of every
 * address space, at PHYS_MAP_BASE + its physical address (the "direct
 * map"), and lists it in boot_info. So every physical page is also a
 * kernel page, phys_to_virt(pa), and the kernel never maps memory for
 * itself after boot: kernel pages are just physical pages.
 *
 * Usable RAM is split in two pools: the kernel pool (kernel pages, kmalloc,
 * page tables) and the user pool (pages of user processes), so user
 * programs can't use up the memory the kernel needs. Each pool is a bitmap
 * over a range of physical pages; pages in the range that aren't usable RAM
 * are marked used.
 */
#include <lib/sync.h>
#include <lib/debug.h>
#include <kernel/bitmap.h>
#include <system.h>
#include <lib/printk.h>
#include <kernel/thread.h>
#include <kernel/memory.h>
#include <kernel/boot_info.h>
#include <kernel/interrupt.h>
#include <kernel/exit.h>

struct pool {
    bitmap pool_bitmap;         // one bit per page, from base
    paddr_t base;
    uint32_t pages;             // pages the bitmap describes
    uint32_t free_pages;
    lock lock;                  // re-entrant
};

static struct pool kernel_pool, user_pool;
static uint16_t* user_refs;     // per page of the user pool: how many mappings it has
mem_block_desc k_block_descs[DESC_CNT]; // Memory descriptors

/* Init the memory block descriptors. */
void block_desc_init(mem_block_desc* desc_array) {
    uint16_t desc_idx, block_size = 16;
    for (desc_idx = 0; desc_idx < DESC_CNT; desc_idx++) {
        desc_array[desc_idx].block_size = block_size;

        /* Init the block number of the arenas. */
        desc_array[desc_idx].blocks_per_arena = (PG_SIZE - sizeof(arena)) / block_size;
        list_init(&desc_array[desc_idx].free_list);

        block_size *= 2;    // Update the size of block
    }
}

// ------------------------------------------------------------- pools --

static void pool_init(struct pool* p, paddr_t base, paddr_t end, uint8_t* bits) {
    p->base = base;
    p->pages = (end - base) / PG_SIZE;
    p->free_pages = 0;
    p->pool_bitmap.bits = bits;
    p->pool_bitmap.bitmap_bytes_len = DIV_ROUND_UP(p->pages, 8);
    memset(bits, 0xff, p->pool_bitmap.bitmap_bytes_len);   // nothing usable yet
    lock_init(&p->lock);
}

/* Mark the pages of [start, end) that belong to p free or used. */
static void pool_mark(struct pool* p, paddr_t start, paddr_t end, int used) {
    paddr_t pool_end = p->base + (paddr_t)p->pages * PG_SIZE;
    if (start < p->base) {
        start = p->base;
    }
    if (end > pool_end) {
        end = pool_end;
    }
    paddr_t pa;
    for (pa = start; pa < end; pa += PG_SIZE) {
        uint32_t bit = (pa - p->base) / PG_SIZE;
        if (!bitmap_scan_test(&p->pool_bitmap, bit) == !used) {
            continue;   // already so
        }
        bitmap_set(&p->pool_bitmap, bit, used);
        if (used) {
            p->free_pages--;
        } else {
            p->free_pages++;
        }
    }
}

/* cnt contiguous pages, the first aligned to `align` pages (a power of
 * two); 0 if there's no such run. */
static paddr_t pool_alloc(struct pool* p, uint32_t cnt, uint32_t align) {
    lock_acquire(&p->lock);
    uint32_t base_page = p->base / PG_SIZE;
    uint32_t start = 0;
    int idx;
    for (;;) {
        idx = bitmap_scan(&p->pool_bitmap, cnt, start);
        if (idx == -1 || (base_page + idx) % align == 0) {
            break;
        }
        // try again from the next aligned page
        start = ((base_page + idx) / align + 1) * align - base_page;
    }
    if (idx == -1) {
        lock_release(&p->lock);
        return 0;
    }
    uint32_t i;
    for (i = 0; i < cnt; i++) {
        bitmap_set(&p->pool_bitmap, idx + i, 1);
    }
    p->free_pages -= cnt;
    lock_release(&p->lock);
    return p->base + (paddr_t)idx * PG_SIZE;
}

static struct pool* pool_of(paddr_t pa) {
    return pa >= user_pool.base ? &user_pool : &kernel_pool;
}

static void pool_free(paddr_t pa, uint32_t cnt) {
    struct pool* p = pool_of(pa);
    ASSERT(pa % PG_SIZE == 0 && pa >= p->base);
    uint32_t bit = (pa - p->base) / PG_SIZE;
    ASSERT(bit + cnt <= p->pages);
    lock_acquire(&p->lock);
    uint32_t i;
    for (i = 0; i < cnt; i++) {
        ASSERT(bitmap_scan_test(&p->pool_bitmap, bit + i));
        bitmap_set(&p->pool_bitmap, bit + i, 0);
    }
    p->free_pages += cnt;
    lock_release(&p->lock);
}

/* Split boot_info's memory into the two pools: the kernel gets the first
 * half of the usable pages (by address), the user pool the rest. The
 * bitmaps and the user pages' reference counts are carved from the first
 * region with room. */
void mem_init(void) {
    struct mem_region* r = boot_info.mem_regions;
    uint32_t n = boot_info.mem_region_count;
    ASSERT(n > 0);

    uint32_t i, total = 0;
    for (i = 0; i < n; i++) {
        total += r[i].len / PG_SIZE;
    }

    // the address where the user pool starts
    paddr_t split = r[n - 1].base + r[n - 1].len;
    uint32_t below = 0;
    for (i = 0; i < n; i++) {
        uint32_t pages = r[i].len / PG_SIZE;
        if (below + pages >= total / 2) {
            split = r[i].base + (paddr_t)(total / 2 - below) * PG_SIZE;
            break;
        }
        below += pages;
    }
    paddr_t start = r[0].base, end = r[n - 1].base + r[n - 1].len;

    uint32_t kbytes = DIV_ROUND_UP((split - start) / PG_SIZE, 8);
    uint32_t ubytes = DIV_ROUND_UP((end - split) / PG_SIZE, 8);
    uint32_t refs_offset = DIV_ROUND_UP(kbytes + ubytes, sizeof(uint16_t)) * sizeof(uint16_t);
    uint32_t refs_bytes = (end - split) / PG_SIZE * sizeof(uint16_t);
    paddr_t bitmap_bytes = DIV_ROUND_UP(refs_offset + refs_bytes, PG_SIZE) * PG_SIZE;
    paddr_t bitmaps = 0;
    for (i = 0; i < n && r[i].len < bitmap_bytes; i++) {
    }
    if (i == n) {
        PANIC("mem_init: no room for the page bitmaps");
    }
    bitmaps = r[i].base;

    uint8_t* bits = phys_to_virt(bitmaps);
    pool_init(&kernel_pool, start, split, bits);
    pool_init(&user_pool, split, end, bits + kbytes);
    user_refs = (uint16_t*)(bits + refs_offset);
    memset(user_refs, 0, refs_bytes);
    for (i = 0; i < n; i++) {
        pool_mark(&kernel_pool, r[i].base, r[i].base + r[i].len, 0);
        pool_mark(&user_pool, r[i].base, r[i].base + r[i].len, 0);
    }
    pool_mark(pool_of(bitmaps), bitmaps, bitmaps + bitmap_bytes, 1);
    pool_mark(&kernel_pool, 0, PG_SIZE, 1);     // 0 means "no page"

    block_desc_init(k_block_descs);
}

/* Free pages in each pool, for the boot message. */
void mem_stats(uint32_t* kernel_free, uint32_t* user_free) {
    *kernel_free = kernel_pool.free_pages;
    *user_free = user_pool.free_pages;
}

// ------------------------------------------------------------ frames --

static uint16_t* refs_of(paddr_t pa) {
    ASSERT(pa >= user_pool.base);
    return &user_refs[(pa - user_pool.base) / PG_SIZE];
}

paddr_t alloc_frame(enum pool_flags pf) {
    paddr_t pa = pool_alloc(pf == PF_KERNEL ? &kernel_pool : &user_pool, 1, 1);
    if (pa != 0) {
        memset(phys_to_virt(pa), 0, PG_SIZE);
        if (pf == PF_USER) {
            *refs_of(pa) = 1;
        }
    }
    return pa;
}

void frame_share(paddr_t pa) {
    lock_acquire(&user_pool.lock);
    ASSERT(*refs_of(pa) > 0 && *refs_of(pa) < 0xffff);
    (*refs_of(pa))++;
    lock_release(&user_pool.lock);
}

static uint16_t frame_refs(paddr_t pa) {
    return *refs_of(pa);
}

void free_frame(paddr_t pa) {
    if (pool_of(pa) == &user_pool) {
        lock_acquire(&user_pool.lock);
        ASSERT(*refs_of(pa) > 0);
        uint16_t left = --*refs_of(pa);
        lock_release(&user_pool.lock);
        if (left > 0) {
            return;     // still mapped elsewhere
        }
    }
    pool_free(pa, 1);
}

void* get_kernel_pages(uint32_t pg_cnt) {
    return get_kernel_pages_aligned(pg_cnt, 1);
}

void* get_kernel_pages_aligned(uint32_t pg_cnt, uint32_t align) {
    ASSERT(pg_cnt > 0 && align > 0 && (align & (align - 1)) == 0);
    paddr_t pa = pool_alloc(&kernel_pool, pg_cnt, align);
    if (pa == 0) {
        return NULL;
    }
    void* va = phys_to_virt(pa);
    memset(va, 0, pg_cnt * PG_SIZE);
    return va;
}

void free_kernel_pages(void* vaddr, uint32_t pg_cnt) {
    paddr_t pa = virt_to_phys(vaddr);
    ASSERT(pa < user_pool.base);
    pool_free(pa, pg_cnt);
}

// ----------------------------------------------------------- kmalloc --

static mem_block* arena2block(arena* arena_, mem_block_desc* desc, uint32_t idx) {
    return (mem_block*)((uintptr_t)arena_ + sizeof(arena) + idx * desc->block_size);
}

static arena* block2arena(mem_block* block) {
    return (arena*)((uintptr_t)block & ~(uintptr_t)(PG_SIZE - 1));
}

/* Blocks of 16..1024 bytes come from arenas of the matching descriptor,
 * larger sizes get whole pages. Runs under the kernel pool's lock. */
void* kmalloc(size_t size) {
    mem_block_desc* descs = k_block_descs;
    if (size == 0 || size >= (size_t)kernel_pool.pages * PG_SIZE) {
        return NULL;
    }

    arena* arena_;
    mem_block* block;
    lock_acquire(&kernel_pool.lock);

    if (size > 1024) {
        uint32_t page_cnt = DIV_ROUND_UP(size + sizeof(arena), PG_SIZE);
        arena_ = get_kernel_pages(page_cnt);
        if (arena_ == NULL) {
            lock_release(&kernel_pool.lock);
            return NULL;
        }
        arena_->desc_idx = 0;
        arena_->cnt = page_cnt;
        arena_->large = true;
        lock_release(&kernel_pool.lock);
        return (void*)(arena_ + 1);
    }

    uint8_t desc_idx;
    for (desc_idx = 0; desc_idx < DESC_CNT; desc_idx++) {
        if (size <= descs[desc_idx].block_size) {
            break;
        }
    }

    /* Apply new arena if the current arenas' free list is empty */
    if (list_empty(&descs[desc_idx].free_list)) {
        arena_ = get_kernel_pages(1);
        if (arena_ == NULL) {
            lock_release(&kernel_pool.lock);
            return NULL;
        }
        arena_->desc_idx = desc_idx;
        arena_->large = false;
        arena_->cnt = descs[desc_idx].blocks_per_arena;
        uint32_t block_idx;

        INTR_STATUS old_status = close_intr();
        for (block_idx = 0; block_idx < descs[desc_idx].blocks_per_arena; block_idx++) {
            block = arena2block(arena_, &descs[desc_idx], block_idx);
            list_append(&descs[desc_idx].free_list, &block->free_elem);
        }
        set_intr_status(old_status);
    }

    block = elem2entry(mem_block, free_elem, list_pop(&(descs[desc_idx].free_list)));
    memset(block, 0, descs[desc_idx].block_size);

    arena_ = block2arena(block);
    arena_->cnt--;                  // update free mem_block count
    lock_release(&kernel_pool.lock);
    return (void*)block;
}

void kfree(void* ptr) {
    if (ptr == NULL) {  // like free(3): freeing NULL does nothing
        return;
    }
    mem_block_desc* descs = k_block_descs;

    lock_acquire(&kernel_pool.lock);
    mem_block* block = ptr;
    arena* arena_ = block2arena(block);

    ASSERT(arena_->large == 0 || arena_->large == 1);

    if (arena_->large == true) {
        free_kernel_pages(arena_, arena_->cnt);
    } else {
        ASSERT(arena_->desc_idx < DESC_CNT);
        mem_block_desc* desc = &descs[arena_->desc_idx];
        list_append(&desc->free_list, &block->free_elem);

        /* Free the arena if all its blocks are free. */
        if (++arena_->cnt == desc->blocks_per_arena) {
            uint32_t block_idx;
            for (block_idx = 0; block_idx < desc->blocks_per_arena; block_idx++) {
                mem_block* b = arena2block(arena_, desc, block_idx);
                list_remove(&b->free_elem);
            }
            free_kernel_pages(arena_, 1);
        }
    }
    lock_release(&kernel_pool.lock);
}

// -------------------------------------------------------- user pages --

bool user_page_add(struct task_struct* t, uintptr_t va) {
    ASSERT(t->pgdir != NULL && va % PG_SIZE == 0 && va < USER_SPACE_END);
    paddr_t pa = alloc_frame(PF_USER);
    if (pa == 0) {
        return false;
    }
    if (!arch_map_user_page(t->pgdir, va, pa, UPAGE_WRITE)) {
        free_frame(pa);
        return false;
    }
    return true;
}

void user_page_remove(struct task_struct* t, uintptr_t va) {
    paddr_t pa = arch_unmap_user_page(t->pgdir, va);
    if (pa != 0) {
        free_frame(pa);
    }
}

bool user_page_present(struct task_struct* t, uintptr_t va) {
    return t->pgdir != NULL && arch_user_page(t->pgdir, va, NULL) != 0;
}

static bool release_page(uintptr_t va, paddr_t pa UNUSED, unsigned flags UNUSED, void* pgd) {
    free_frame(arch_unmap_user_page(pgd, va));
    return true;
}

/* exit and exec: every page, and the page tables (the top-level one goes
 * when the task is reaped). */
void user_pages_release(struct task_struct* t) {
    arch_walk_user_pages(t->pgdir, release_page, t->pgdir);
    arch_pgd_free_user(t->pgdir);
}

struct share_args {
    pgd_t* from;
    pgd_t* to;
};

static bool share_page(uintptr_t va, paddr_t pa, unsigned flags, void* arg) {
    struct share_args* s = arg;
    if (!arch_map_user_page(s->to, va, pa, UPAGE_COW)) {
        return false;
    }
    frame_share(pa);
    if (flags & UPAGE_WRITE) {     // from now on a write copies it
        arch_set_user_page_flags(s->from, va, UPAGE_COW);
    }
    return true;
}

static bool count_page(uintptr_t va UNUSED, paddr_t pa UNUSED, unsigned flags UNUSED, void* n) {
    (*(uint32_t*)n)++;
    return true;
}

/* fork: give `to` (with an empty user space) every page of `from`, shared
 * copy-on-write; the first of them to write a page gets its own copy (see
 * user_page_unshare). Like a fork that copies, it fails if the user pool
 * couldn't hold a copy of `from`: a write could otherwise find no memory
 * (and kill the writer) right after. On failure the pages shared so far
 * stay mapped in `to`. */
bool user_pages_share(struct task_struct* from, struct task_struct* to) {
    uint32_t pages = 0;
    arch_walk_user_pages(from->pgdir, count_page, &pages);
    if (pages > user_pool.free_pages) {
        return false;
    }
    struct share_args s = {from->pgdir, to->pgdir};
    return arch_walk_user_pages(from->pgdir, share_page, &s);
}

/* Make t's copy-on-write page at va its own and writable: copy it, unless
 * nobody else maps it any more. False if out of memory. */
static bool user_page_unshare(struct task_struct* t, uintptr_t va) {
    unsigned flags;
    paddr_t pa = arch_user_page(t->pgdir, va, &flags);
    if (pa == 0 || !(flags & UPAGE_COW)) {
        return pa != 0 && (flags & UPAGE_WRITE);
    }
    if (frame_refs(pa) == 1) {
        arch_set_user_page_flags(t->pgdir, va, UPAGE_WRITE);
        return true;
    }
    paddr_t copy = alloc_frame(PF_USER);
    if (copy == 0) {
        return false;
    }
    memcpy(phys_to_virt(copy), phys_to_virt(pa), PG_SIZE);
    arch_sync_icache(phys_to_virt(copy), PG_SIZE);     // it may hold code
    arch_unmap_user_page(t->pgdir, va);
    arch_map_user_page(t->pgdir, va, copy, UPAGE_WRITE);   // the table is there: can't fail
    free_frame(pa);
    return true;
}

// --------------------------------------------------------- user faults --

static bool in_stack(uintptr_t va) {
    return va >= USER_STACK_LIMIT && va < USER_STACK_TOP;
}

/* The page at va (page aligned) is mapped in t, now if not before: pages
 * of the stack are mapped the first time they're used. */
static bool user_page_reachable(struct task_struct* t, uintptr_t page) {
    if (user_page_present(t, page)) {
        return true;
    }
    return in_stack(page) && user_page_add(t, page);
}

enum fault_result { FAULT_HANDLED, FAULT_BAD_ACCESS, FAULT_NO_MEMORY };

static enum fault_result fault_result(struct task_struct* cur, uintptr_t addr, bool write) {
    if (cur->pgdir == NULL || addr >= USER_SPACE_END) {
        return FAULT_BAD_ACCESS;
    }
    uintptr_t page = addr & ~(uintptr_t)(PG_SIZE - 1);
    unsigned flags;
    if (arch_user_page(cur->pgdir, page, &flags) == 0) {     // the stack growing?
        if (!in_stack(page)) {
            return FAULT_BAD_ACCESS;
        }
        return user_page_add(cur, page) ? FAULT_HANDLED : FAULT_NO_MEMORY;
    }
    if (!write || !(flags & UPAGE_COW)) {
        return FAULT_BAD_ACCESS;
    }
    return user_page_unshare(cur, page) ? FAULT_HANDLED : FAULT_NO_MEMORY;
}

bool user_page_fault(uintptr_t addr, bool write) {
    struct task_struct* cur = running_thread();
    switch (fault_result(cur, addr, write)) {
    case FAULT_HANDLED:
        return true;
    case FAULT_NO_MEMORY:
        /* A page the program is entitled to, but no memory for it (a
         * copy-on-write page needs its copy now, not at fork). init can't
         * die: it waits for memory instead. */
        if (cur->pid == INIT_PID) {
            thread_yield();
            return true;
        }
        printk("\n[kernel] %s (pid %d) killed: out of memory at %p\n",
               cur->name, cur->pid, (void*)addr);
        exit_process(EXIT_SIGNALED(SIGKILL));
    default:
        return false;
    }
}

// ----------------------------------------------- syscall pointer checks --

/* A syscall may use [ptr, ptr + len): it is user space, mapped in the
 * calling process (stack pages it hasn't touched yet get mapped now).
 * Processes have one thread, so it stays mapped while the syscall runs. */
bool user_range_ok(const void* ptr, size_t len) {
    struct task_struct* cur = running_thread();
    uintptr_t start = (uintptr_t)ptr;
    uintptr_t end = start + len;     // exclusive
    if (len == 0) {
        return true;
    }
    if (end < start || end > USER_SPACE_END) {
        return false;
    }
    uintptr_t page;
    for (page = start & ~(uintptr_t)(PG_SIZE - 1); page < end; page += PG_SIZE) {
        if (!user_page_reachable(cur, page)) {
            return false;
        }
    }
    return true;
}

/* A syscall may write [ptr, ptr + len): like user_range_ok, and none of
 * it is shared copy-on-write any more, so the kernel's writes stay this
 * process's. */
bool user_range_writable(void* ptr, size_t len) {
    if (!user_range_ok(ptr, len)) {
        return false;
    }
    struct task_struct* cur = running_thread();
    uintptr_t start = (uintptr_t)ptr, page;
    for (page = start & ~(uintptr_t)(PG_SIZE - 1); page < start + len; page += PG_SIZE) {
        if (!user_page_unshare(cur, page)) {
            return false;
        }
    }
    return true;
}

/* A syscall may read str: a NUL-terminated string of at most max_len bytes
 * (NUL included) in mapped user space. */
bool user_str_ok(const char* str, size_t max_len) {
    struct task_struct* cur = running_thread();
    uintptr_t addr = (uintptr_t)str;
    size_t i;
    for (i = 0; i < max_len; i++, addr++) {
        if (addr >= USER_SPACE_END) {
            return false;
        }
        if ((i == 0 || addr % PG_SIZE == 0)
                && !user_page_reachable(cur, addr & ~(uintptr_t)(PG_SIZE - 1))) {
            return false;
        }
        if (*(const char*)addr == 0) {
            return true;
        }
    }
    return false;
}

// --------------------------------------------------------------- brk --

/* brk(2): move the end of the calling process's heap ("break") to new_brk.
 * The heap is [heap_start, brk), set up by exec right after the program's
 * segments; pages are mapped (zeroed) as it grows and freed as it shrinks.
 * Returns the break afterwards: unchanged if new_brk is 0, out of range or
 * there isn't enough memory. User programs' malloc is built on this. */
uintptr_t sys_brk(uintptr_t new_brk) {
    struct task_struct* cur = running_thread();
    if (new_brk == 0 || new_brk < cur->heap_start || new_brk > USER_HEAP_LIMIT) {
        return cur->brk;
    }

    uintptr_t old_end = DIV_ROUND_UP(cur->brk, PG_SIZE) * PG_SIZE;
    uintptr_t new_end = DIV_ROUND_UP(new_brk, PG_SIZE) * PG_SIZE;
    uintptr_t page;
    for (page = old_end; page < new_end; page += PG_SIZE) {
        if (user_page_present(cur, page) || !user_page_add(cur, page)) {
            while (page > old_end) {    // undo the pages mapped so far
                page -= PG_SIZE;
                user_page_remove(cur, page);
            }
            return cur->brk;
        }
    }
    for (page = new_end; page < old_end; page += PG_SIZE) {
        user_page_remove(cur, page);
    }
    cur->brk = new_brk;
    return new_brk;
}
