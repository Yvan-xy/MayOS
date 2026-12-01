#include <lib/sync.h>
#include <lib/debug.h>
#include <kernel/bitmap.h>
#include <system.h>
#include <lib/printk.h>
#include <kernel/thread.h>
#include <kernel/memory.h>
#include <kernel/process.h>
#include <kernel/interrupt.h>

#define PG_SIZE 4096

/* Kernel stack start at 0xc009f000, pcb start at 0xc009e000.
 * A Page frame can present 128MB memory.
 * So we set Bitmap base at 0xc009a000, then we can present 512MB memory.
 */
#define MEM_BITMAP_BASE     0xc009a000
#define MEM_BITMAP_BYTES    0x4000      // up to the main thread's PCB at 0xc009e000

#define K_HEAP_START        0xc0100000

#define KERNEL_USED_MEMORY  0x00100000  // Low 1MB memory used by kernel

struct pool {
    bitmap pool_bitmap;         // Use bitmap to manage memory pool
    uint32_t phy_addr_start;    // The start phy_addr of this pool
    uint32_t pool_size;         // Memory size of the pool
    lock lock;
};

struct pool kernel_pool, user_pool;     // Memory pool for kernel and user
struct virtual_addr kernel_vaddr;       // Manage kernel virtual address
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

/* Init kernel memory pool */
static void mem_pool_init(uint32_t all_memory) {
    /* 1 PDT and 255 page table. 0 and 768 stand the same page table */
    uint32_t page_table_size = PG_SIZE * 256;   // 1MB

    uint32_t used_mem = page_table_size + KERNEL_USED_MEMORY;
    uint32_t free_mem = all_memory - used_mem;

    /* 1 page is 4KB size */
    uint32_t all_free_pages = free_mem / PG_SIZE;

    /* Three bitmaps live in MEM_BITMAP_BYTES: kernel pool, user pool and kernel
     * vaddrs, i.e. 3 * (pages / 2) bits. Ignore memory they can't describe
     * (about 340 MB) instead of overrunning the boot stack at 0xc009e000. */
    uint32_t max_free_pages = MEM_BITMAP_BYTES * 8 / 3 * 2;
    if (all_free_pages > max_free_pages) {
        all_free_pages = max_free_pages;
    }

    /* Get kernel and user page numbers */
    uint32_t kernel_free_pages = all_free_pages / 2;
    uint32_t user_free_pages = all_free_pages - kernel_free_pages;

    /* Get kernel and user bitmap length, 1 bit record 1 page */
    uint32_t kbm_length = kernel_free_pages / 8;
    uint32_t ubm_length = user_free_pages / 8;

    uint32_t kp_start = used_mem;   // kernel memory pool start
    uint32_t up_start = used_mem + kernel_free_pages * PG_SIZE; // user memory pool start


    kernel_pool.phy_addr_start = kp_start;  // Set kernel phy_addr start
    user_pool.phy_addr_start   = up_start;  // Set user phy_addr start

    /* Set kernel and user pool size */
    kernel_pool.pool_size = kernel_free_pages * PG_SIZE;
    user_pool.pool_size   = user_free_pages * PG_SIZE;


    /* Set bitmap length */
    kernel_pool.pool_bitmap.bitmap_bytes_len = kbm_length;
    user_pool.pool_bitmap.bitmap_bytes_len   = ubm_length;

    kernel_pool.pool_bitmap.bits = (void*)MEM_BITMAP_BASE;

    user_pool.pool_bitmap.bits = (void*)(MEM_BITMAP_BASE + kbm_length);

#if 0
    /* -------- LOGS --------*/
    LOG("All free pages", all_free_pages);

    LOG("Kernel free pages", kernel_free_pages);

    LOG("Kernel Pool Bit Map Start", kernel_pool.pool_bitmap.bits);

    LOG("Kernel Pool phy_addr_start", kernel_pool.phy_addr_start);

    LOG("Kernel Pool Size", kernel_pool.pool_size);
    ENDL;

    LOG("User free pages", user_free_pages);

    LOG("User Pool Bit Map Start", user_pool.pool_bitmap.bits);

    LOG("User Pool phy_addr_start", user_pool.phy_addr_start);

    LOG("User Pool Size", user_pool.pool_size);
#endif

    /* Clear bitmaps */
    bitmap_init(&kernel_pool.pool_bitmap);
    bitmap_init(&user_pool.pool_bitmap);

    lock_init( &kernel_pool.lock );
    lock_init( &user_pool.lock );

    // Init kernel virtual address bitmap
    kernel_vaddr.vaddr_bitmap.bitmap_bytes_len = kbm_length;
    kernel_vaddr.vaddr_bitmap.bits = (void*)(MEM_BITMAP_BASE + kbm_length + ubm_length);
    kernel_vaddr.vaddr_start = K_HEAP_START;

    bitmap_init(&kernel_vaddr.vaddr_bitmap);
}

void mem_init() {
    uint32_t total_memorys = (*(uint32_t*) (0xb00));

    mem_pool_init(total_memorys);
    block_desc_init(k_block_descs);
}

/* Apply pg_cnt virtual page
 *  return virtual address if success
 *  return NULL if failed
 */
static void* vaddr_get(enum pool_flags pf, uint32_t pg_cnt) {
    int vaddr_start = 0, bit_idx_start = -1;
    uint32_t cnt = 0;
    if (pf == PF_KERNEL) {  // Kernel thread

        /* Search for continuous pages */
        bit_idx_start = bitmap_scan(&kernel_vaddr.vaddr_bitmap, pg_cnt, SKIP_ZERO);

        if (bit_idx_start == -1) {  // if failed, return NULL
            return NULL;
        }

        /* Set these bits to 1 */
        while (cnt < pg_cnt) {
            bitmap_set(&kernel_vaddr.vaddr_bitmap, bit_idx_start + cnt++, 1);
        }

        vaddr_start = kernel_vaddr.vaddr_start + bit_idx_start * PG_SIZE;
    } else {
        /* User space is laid out by exec (segments, stack) and brk (heap),
         * which map pages at chosen addresses with get_a_page. */
        PANIC("vaddr_get: user pages are mapped at fixed addresses");
    }
    return (void*)vaddr_start;
}

/* Get vaddr's PTE address. */
uint32_t* pte_ptr(uint32_t vaddr) {
    uint32_t* pte = (uint32_t*)(0xffc00000 + ((vaddr & 0xffc00000) >> 10) + \
                                PTE_IDX(vaddr) * 4);
    return pte;
}

/* Get vaddr's PDE address. */
uint32_t* pde_ptr(uint32_t vaddr) {
    uint32_t* pde = (uint32_t*)((0xfffff000) + PDE_IDX(vaddr) * 4);
    return pde;
}

static void* palloc(struct pool* m_pool) {
    /* Find a physical page. */
    int bit_idx = bitmap_scan(&m_pool->pool_bitmap, 1, SKIP_ZERO);

    if (bit_idx == -1) {    // return NULL if failed
        return NULL;
    }

    // Set the bit of the page to 1
    bitmap_set(&m_pool->pool_bitmap, bit_idx, 1);

    /* Calc the physical address start. */
    uint32_t page_phyaddr = ((bit_idx * PG_SIZE) + m_pool->phy_addr_start);
    return (void*) page_phyaddr;
}

/* Map vaddr to page_phyaddr in the current page directory, creating the page
 * table if needed. Returns false if no page for the page table was left. */
static bool page_table_add(void* _vaddr, void* _page_phyaddr) {
    uint32_t vaddr = (uint32_t)_vaddr;
    uint32_t page_phyaddr = (uint32_t)_page_phyaddr;
    uint32_t* pte = pte_ptr(vaddr);
    uint32_t* pde = pde_ptr(vaddr);
    // only user space is reachable from ring 3
    uint32_t us = vaddr < USER_SPACE_END ? PG_US_U : PG_US_S;

    if (!(*pde & PG_P_1)) {    // create PDE if not exist
        /* Page tables always come from the kernel pool, whatever pool the
         * caller allocates from, so its lock is needed here. */
        lock_acquire(&kernel_pool.lock);
        uint32_t pde_phyaddr = (uint32_t)palloc(&kernel_pool);
        lock_release(&kernel_pool.lock);
        if (pde_phyaddr == 0) {
            return false;
        }

        *pde = (pde_phyaddr | us | PG_RW_W | PG_P_1);

        /* Clear the new page table through the recursive mapping */
        memset((void*)((uint32_t)pte & 0xfffff000), 0, PG_SIZE);
    }

    /* The PTE should not exist. */
    if (*pte & PG_P_1) {
        PANIC("page_table_add: PTE repeat!");
    }
    *pte = (page_phyaddr | us | PG_RW_W | PG_P_1);
    return true;
}


/*
 * There are three steps to apply several pages.
 *  1. vaddr_get() to get virtual address -- vaddr.
 *  2. palloc() to get the physical memorys -- page_phyaddr.
 *  3. page_table_add(vaddr, page_phyaddr) to map the virtual address and physical page address.
 * If memory runs out half way, everything done so far is undone.
 */
void* malloc_page(enum pool_flags pf, uint32_t pg_cnt) {
    ASSERT(pg_cnt > 0 && pg_cnt < 3840);
    void* vaddr_start = vaddr_get(pf, pg_cnt);
    if (vaddr_start == NULL) {
        return NULL;
    }

    struct pool* mem_pool = pf & PF_KERNEL ? &kernel_pool : &user_pool;
    uint32_t mapped;

    for (mapped = 0; mapped < pg_cnt; mapped++) {
        void* vaddr = (void*)((uint32_t)vaddr_start + mapped * PG_SIZE);
        void* page_phyaddr = palloc(mem_pool);  // Alloc physical page
        if (page_phyaddr != NULL && page_table_add(vaddr, page_phyaddr)) {
            continue;
        }

        /* Out of memory: release this page, the pages mapped so far and the
         * virtual addresses that were never mapped. */
        if (page_phyaddr != NULL) {
            pfree((uint32_t)page_phyaddr);
        }
        if (mapped > 0) {
            mfree_page(pf, vaddr_start, mapped);
        }
        vaddr_remove(pf, vaddr, pg_cnt - mapped);
        return NULL;
    }
    return vaddr_start;
}

/* Apply one page from kernel pool
 *  return vaddr if success
 *  return NULL if failed
 */
void* get_kernel_pages(uint32_t pg_cnt) {
    lock_acquire(&kernel_pool.lock);
    void* vaddr = malloc_page(PF_KERNEL, pg_cnt);
    if (vaddr != NULL) {
        memset(vaddr, 0, pg_cnt * PG_SIZE);
    }
    lock_release(&kernel_pool.lock);
    return vaddr;
}

/* Map the page at vaddr (page aligned) to a new physical page from the pool,
 * and zero it. */
void* get_a_page(enum pool_flags pf, uint32_t vaddr) {
    /* Choose the memory pool according to the pool_flag. */
    struct pool* mem_pool = pf & PF_KERNEL ? &kernel_pool : &user_pool;
    lock_acquire(&mem_pool->lock);

    struct task_struct* cur_task = running_thread();
    struct virtual_addr* va;

    if (cur_task->pgdir != NULL && pf == PF_USER) {     // User mode
        va = &cur_task->userprog_vaddr;
    } else if (cur_task->pgdir == NULL && pf == PF_KERNEL) {    // Kernel mode
        va = &kernel_vaddr;
    } else {
        PANIC("get_a_page: Not allow kernel alloc userspace or user alloc kernel space by get_a_page\n");
    }
    ASSERT(vaddr >= va->vaddr_start && vaddr % PG_SIZE == 0);

    void* page_phyaddr = palloc(mem_pool);
    if (page_phyaddr == NULL || !page_table_add((void*)vaddr, page_phyaddr)) {
        if (page_phyaddr != NULL) {
            pfree((uint32_t)page_phyaddr);
        }
        lock_release(&mem_pool->lock);
        return NULL;
    }

    /* Set the virtual bitmap to 1. */
    bitmap_set(&va->vaddr_bitmap, (vaddr - va->vaddr_start) / PG_SIZE, 1);
    memset((void*)vaddr, 0, PG_SIZE);
    lock_release(&mem_pool->lock);
    return (void*)vaddr;
}

/* Map the virtual address to the physical address. */
uint32_t addr_v2p(uint32_t vaddr) {
    /* Get the PTE address. */
    uint32_t* pte = pte_ptr(vaddr);

    /* Clear the attribute bits and add the low 12 bits. */
    return((*pte & 0xfffff000) + (vaddr & 0x00000fff));
}

static mem_block* arena2block(arena* arena_, mem_block_desc* desc, uint32_t idx) {
    return (mem_block*)((uint32_t)arena_ + sizeof(arena) + idx * desc->block_size);
}

static arena* block2arena(mem_block* block) {
    return (arena*)((uint32_t)block & 0xfffff000);
}

/* Allocate size bytes from the given pool: blocks of 16..1024 bytes come from
 * arenas of the matching descriptor, larger sizes get whole pages. */
static void* block_malloc(enum pool_flags PF, mem_block_desc* descs, uint32_t size) {
    struct pool* mem_pool = PF == PF_KERNEL ? &kernel_pool : &user_pool;
    uint32_t pool_size = mem_pool->pool_size;

    if (!(size > 0 && size < pool_size)) {
        return NULL;
    }

    arena* arena_;
    mem_block* block;
    lock_acquire(&mem_pool->lock);

    if (size > 1024) {  // if size greater than 1024
        uint32_t page_cnt = DIV_ROUND_UP(size + sizeof(arena), PG_SIZE);
        arena_ = malloc_page(PF, page_cnt);

        if (arena_ != NULL) {
            memset(arena_, 0, page_cnt * PG_SIZE);
            arena_->desc_idx = 0;
            arena_->cnt = page_cnt;
            arena_->large = true;
            lock_release(&mem_pool->lock);
            return (void*)(arena_ + 1);
        } else {
            lock_release(&mem_pool->lock);
            return NULL;
        }
    } else {    // if size not greater than 1024
        uint8_t desc_idx;

        /* Get fix descriptor */
        for (desc_idx = 0; desc_idx < DESC_CNT; desc_idx++) {
            if (size <= descs[desc_idx].block_size) {
                break;
            }
        }

        /* Apply new arena if the current aneras' free list is empty */
        if (list_empty(&descs[desc_idx].free_list)) {
            arena_ = malloc_page(PF, 1);
            if (arena_ == NULL) {
                lock_release(&mem_pool->lock);
                return NULL;
            }
            memset(arena_, 0, PG_SIZE);

            arena_->desc_idx = desc_idx;
            arena_->large = false;
            arena_->cnt = descs[desc_idx].blocks_per_arena;
            uint32_t block_idx;

            INTR_STATUS old_status = close_intr();

            /* Insert these blocks into the descriptor's free_list */
            for (block_idx = 0; block_idx < descs[desc_idx].blocks_per_arena; block_idx++) {
                block = arena2block(arena_, &descs[desc_idx], block_idx);
                list_append(&descs[desc_idx].free_list, &block->free_elem);
            }
            set_intr_status(old_status);
        }

        block = elem2entry(mem_block, free_elem,
                           list_pop(&(descs[desc_idx].free_list)));
        memset(block, 0, descs[desc_idx].block_size);

        arena_ = block2arena(block);
        arena_->cnt--;                  // update free mem_block count
        lock_release(&mem_pool->lock);
        return (void*)block;
    }
}

/* Kernel memory, mapped in every address space, whoever calls. Use it for
 * anything shared between processes or that outlives the calling syscall. */
void* kmalloc(uint32_t size) {
    return block_malloc(PF_KERNEL, k_block_descs, size);
}

/* Clear the bitmap of the memory pool */
/* Takes the pool's lock (re-entrant): callers such as exec, exit and
 * thread_exit free pages without holding it. */
void pfree(uint32_t pg_phy_addr) {
    struct pool* mem_pool;
    uint32_t bit_idx = 0;
    if (pg_phy_addr >= user_pool.phy_addr_start) {
        mem_pool = &user_pool;
        bit_idx = (pg_phy_addr - user_pool.phy_addr_start) / PG_SIZE;
    } else {
        mem_pool = &kernel_pool;
        bit_idx = (pg_phy_addr - kernel_pool.phy_addr_start) / PG_SIZE;
    }
    lock_acquire(&mem_pool->lock);
    bitmap_set(&mem_pool->pool_bitmap, bit_idx, 0);
    lock_release(&mem_pool->lock);
}

/* Remove the page table entry */
void page_table_pte_remove(uint32_t vaddr) {
    uint32_t* pte = pte_ptr(vaddr);
    *pte &= ~PG_P_1;        // clear the pte's P bit
    /* invlpg takes the page as a memory operand: "(%0)" names the page at
     * vaddr. The old `"m" (vaddr)` flushed the page holding the local
     * variable instead, so freed pages stayed reachable through the TLB. */
    __asm__ __volatile__ ("invlpg (%0)" : : "r" (vaddr) : "memory");  // update tlb
}

/* Clear the bitmap of the virtual memory pool */
void vaddr_remove(enum pool_flags pf, void* _vaddr, uint32_t pg_cnt) {
    uint32_t bit_idx_start = 0;
    uint32_t vaddr = (uint32_t)_vaddr, cnt = 0;

    if (pf == PF_KERNEL) {  // kernel virtual memory pool
        bit_idx_start = (vaddr - kernel_vaddr.vaddr_start) / PG_SIZE;
        while (cnt < pg_cnt) {
            bitmap_set(&kernel_vaddr.vaddr_bitmap, bit_idx_start + cnt++, 0);
        }
    } else {    // user virtual memory pool
        struct task_struct* cur_thread = running_thread();
        bit_idx_start = (vaddr - cur_thread->userprog_vaddr.vaddr_start) / PG_SIZE;
        while (cnt < pg_cnt) {
            bitmap_set(&cur_thread->userprog_vaddr.vaddr_bitmap, bit_idx_start + cnt++, 0);
        }
    }
}

void mfree_page(enum pool_flags pf, void* _vaddr, uint32_t pg_cnt) {
    uint32_t pg_phy_addr;
    uint32_t vaddr = (int32_t)_vaddr, page_cnt = 0;
    ASSERT(pg_cnt >= 1 && vaddr % PG_SIZE == 0);
    /* The kernel vaddr bitmap and kernel page tables are shared: take the
     * lock vaddr_get(PF_KERNEL) runs under (callers like exit don't hold it).
     * A process's own vaddr bitmap is only touched by that process. */
    if (pf == PF_KERNEL) {
        lock_acquire(&kernel_pool.lock);
    }
    pg_phy_addr = addr_v2p(vaddr);

    if (pg_phy_addr >= user_pool.phy_addr_start) {  // user memory
        vaddr -= PG_SIZE;
        while (page_cnt < pg_cnt) {
            vaddr += PG_SIZE;
            pg_phy_addr = addr_v2p(vaddr);

            /* Make sure the memory is belong to user and aligned */
            ASSERT((pg_phy_addr % PG_SIZE) == 0 && pg_phy_addr >= user_pool.phy_addr_start);

            /* Free the physical page frame */
            pfree(pg_phy_addr);

            /* Delete the virtual address in Page table */
            page_table_pte_remove(vaddr);

            page_cnt++;
        }

        /* Clear the corresponding bits in bitmap */
        vaddr_remove(pf, _vaddr, pg_cnt);
    } else {    // kernel memory
        vaddr -= PG_SIZE;
        while (page_cnt < pg_cnt) {
            vaddr += PG_SIZE;
            pg_phy_addr = addr_v2p(vaddr);

            /* Make sure the memory is belong to kernel and aligned */
            ASSERT((pg_phy_addr % PG_SIZE) == 0 && \
                   pg_phy_addr >= kernel_pool.phy_addr_start && \
                   pg_phy_addr < user_pool.phy_addr_start);

            /* Free the physical page frame */
            pfree(pg_phy_addr);

            /* Delete the virtual address in Page table */
            page_table_pte_remove(vaddr);

            page_cnt++;
        }

        /* Clear the corresponding bits in bitmap */
        vaddr_remove(pf, _vaddr, pg_cnt);
    }
    if (pf == PF_KERNEL) {
        lock_release(&kernel_pool.lock);
    }
}

void free_a_phy_page(uint32_t pg_phy_addr) {
    pfree(pg_phy_addr);
}

void* get_a_page_without_opvaddrbitmap(enum pool_flags pf, uint32_t vaddr) {
    struct pool* mem_pool = pf & PF_KERNEL ? &kernel_pool : &user_pool;
    lock_acquire(&mem_pool->lock);
    void* page_phyaddr = palloc(mem_pool);
    if (page_phyaddr == NULL || !page_table_add((void*)vaddr, page_phyaddr)) {
        if (page_phyaddr != NULL) {
            pfree((uint32_t)page_phyaddr);
        }
        lock_release(&mem_pool->lock);
        return NULL;
    }
    lock_release(&mem_pool->lock);
    return (void*)vaddr;
}

/* Free a block from block_malloc(PF, descs, ...). */
static void block_free(enum pool_flags PF, mem_block_desc* descs, void* ptr) {
    struct pool* mem_pool = PF == PF_KERNEL ? &kernel_pool : &user_pool;
    if (PF == PF_KERNEL) {
        ASSERT((uint32_t)ptr >= K_HEAP_START);
    }

    lock_acquire(&mem_pool->lock);
    mem_block* block = ptr;
    arena* arena_ = block2arena(block);

    ASSERT(arena_->large == 0 || arena_->large == 1);

    /* Free all pages if it is large block,
     * recovery the block to free list if it is not large block.
     */
    if (arena_->large == true) {
        mfree_page(PF, arena_, arena_->cnt);
    } else {
        ASSERT(arena_->desc_idx < DESC_CNT);
        mem_block_desc* desc = &descs[arena_->desc_idx];
        list_append(&desc->free_list, &block->free_elem);

        /* Free the arena if its all blocks is free. */
        if (++arena_->cnt == desc->blocks_per_arena) {
            uint32_t block_idx;
            for (block_idx = 0; block_idx < desc->blocks_per_arena; block_idx++) {
                mem_block* b = arena2block(arena_, desc, block_idx);
                list_remove(&b->free_elem); // remove all blocks of this arena from free list
            }
            mfree_page(PF, arena_, 1);
        }
    }
    lock_release(&mem_pool->lock);
}

void kfree(void* ptr) {
    if (ptr == NULL) {  // like free(3): freeing NULL does nothing
        return;
    }
    block_free(PF_KERNEL, k_block_descs, ptr);
}

static bool page_mapped(uint32_t vaddr) {
    // only look at the PTE once its page table is known to exist
    return (*pde_ptr(vaddr) & PG_P_1) && (*pte_ptr(vaddr) & PG_P_1);
}

// the page at vaddr is mapped in the current address space, for ring 3
static bool user_page_ok(uint32_t vaddr) {
    uint32_t pde = *pde_ptr(vaddr);
    if (!(pde & PG_P_1) || !(pde & PG_US_U)) {
        return false;
    }
    uint32_t pte = *pte_ptr(vaddr);
    return (pte & PG_P_1) && (pte & PG_US_U);
}

/* A syscall may use [ptr, ptr + len): it is user space, mapped in the
 * calling process. Processes have one thread, so it stays mapped while the
 * syscall runs. */
bool user_range_ok(const void* ptr, uint32_t len) {
    uint32_t start = (uint32_t)(uintptr_t)ptr;
    uint32_t end = start + len;     // exclusive
    if (len == 0) {
        return true;
    }
    if (end < start || end > USER_SPACE_END) {
        return false;
    }
    uint32_t page;
    for (page = start & 0xfffff000; page < end; page += PG_SIZE) {
        if (!user_page_ok(page)) {
            return false;
        }
    }
    return true;
}

/* A syscall may read str: a NUL-terminated string of at most max_len bytes
 * (NUL included) in mapped user space. */
bool user_str_ok(const char* str, uint32_t max_len) {
    uint32_t addr = (uint32_t)(uintptr_t)str;
    uint32_t i;
    for (i = 0; i < max_len; i++, addr++) {
        if (addr >= USER_SPACE_END) {
            return false;
        }
        if ((i == 0 || addr % PG_SIZE == 0) && !user_page_ok(addr & 0xfffff000)) {
            return false;
        }
        if (*(const char*)(uintptr_t)addr == 0) {
            return true;
        }
    }
    return false;
}

/* brk(2): move the end of the calling process's heap ("break") to new_brk.
 * The heap is [heap_start, brk), set up by exec right after the program's
 * segments; pages are mapped (zeroed) as it grows and freed as it shrinks.
 * Returns the break afterwards: unchanged if new_brk is 0, out of range or
 * there isn't enough memory. User programs' malloc is built on this. */
uint32_t sys_brk(uint32_t new_brk) {
    struct task_struct* cur = running_thread();
    if (new_brk == 0 || new_brk < cur->heap_start || new_brk > USER_HEAP_LIMIT) {
        return cur->brk;
    }

    uint32_t old_end = DIV_ROUND_UP(cur->brk, PG_SIZE) * PG_SIZE;
    uint32_t new_end = DIV_ROUND_UP(new_brk, PG_SIZE) * PG_SIZE;
    uint32_t page;
    for (page = old_end; page < new_end; page += PG_SIZE) {
        if (page_mapped(page) || get_a_page(PF_USER, page) == NULL) {
            if (page > old_end) {   // undo the pages mapped so far
                mfree_page(PF_USER, (void*)old_end, (page - old_end) / PG_SIZE);
            }
            return cur->brk;
        }
    }
    if (new_end < old_end) {
        mfree_page(PF_USER, (void*)new_end, (old_end - new_end) / PG_SIZE);
    }
    cur->brk = new_brk;
    return new_brk;
}

void mem_pools_lock(void) {
    lock_acquire(&user_pool.lock);
    lock_acquire(&kernel_pool.lock);
}

void mem_pools_unlock(void) {
    lock_release(&kernel_pool.lock);
    lock_release(&user_pool.lock);
}