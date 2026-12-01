#ifndef MAY_MEMORY_H
#define MAY_MEMORY_H

#include <lib/list.h>
#include <kernel/bitmap.h>
#include <stdint.h>
#include <stdbool.h>

enum pool_flags {
    PF_KERNEL = 1,  // Kernel memory pool
    PF_USER = 2     // User memory pool
};

#include <arch/paging.h>    // page-table flags and operations

struct virtual_addr {
    struct _bitmap vaddr_bitmap;
    uint32_t vaddr_start;
};

typedef struct _mem_block {
    list_elem free_elem;
} mem_block;

typedef struct _mem_block_desc {
    uint32_t block_size;            // Size of the memory block
    uint32_t blocks_per_arena;      // The block number of the arena
    list free_list;                 // Free mem_block list
} mem_block_desc;

typedef struct _arena {
    uint32_t desc_idx;              // which of k_block_descs the arena belongs to
    uint32_t cnt;                   // free blocks, or pages if large
    int large;
} arena;

#define DESC_CNT 7                  // Number of descriptors 16 ~ 1024

extern struct pool kernel_pool, user_pool;
void mem_init(uint32_t mem_bytes);
void block_desc_init(mem_block_desc* desc_array);

// static void* vaddr_get(enum pool_flags pf, uint32_t pg_cnt);
// static void* palloc(struct pool* m_pool);
// static void page_table_add(void* _vaddr, void* _page_phyaddr);
void* malloc_page(enum pool_flags pf, uint32_t pg_cnt);
uint32_t alloc_page_table_frame(void);  // for paging.c: a kernel-pool page, 0 if none

void* get_kernel_pages(uint32_t pg_cnt);
void* get_a_page(enum pool_flags pf, uint32_t vaddr);

void pfree(uint32_t pg_phy_addr);
void vaddr_remove(enum pool_flags pf, void* _vaddr, uint32_t pg_cnt);

void* get_a_page_without_opvaddrbitmap(enum pool_flags pf, uint32_t vaddr);
void free_a_phy_page(uint32_t pg_phy_addr);
void mfree_page(enum pool_flags pf, void* _vaddr, uint32_t pg_cnt);

uint32_t sys_brk(uint32_t new_brk);

/* Checks for pointers that syscalls get from user programs. */
bool user_range_ok(const void* ptr, uint32_t len);
bool user_str_ok(const char* str, uint32_t max_len);
void* kmalloc(uint32_t size);
void kfree(void* ptr);

/* Hold both pool locks, user then kernel, e.g. while the page directory of
 * another process is active and blocking would switch it back. */
void mem_pools_lock(void);
void mem_pools_unlock(void);

#endif