#ifndef MAY_MEMORY_H
#define MAY_MEMORY_H

/* Physical memory, kernel allocation and user pages (kernel/memory.c). */

#include <lib/list.h>
#include <kernel/bitmap.h>
#include <kernel/mmu.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

enum pool_flags {
    PF_KERNEL = 1,  // Kernel memory pool
    PF_USER = 2     // User memory pool
};

typedef struct _mem_block {
    list_elem free_elem;
} mem_block;

typedef struct _mem_block_desc {
    uint32_t block_size;            // Size of the memory block
    uint32_t blocks_per_arena;      // The block number of the arena
    list free_list;                 // Free mem_block list
} mem_block_desc;

/* At the start of each kmalloc page (or run of pages); 16 bytes, so the
 * blocks after it are 16-byte aligned like any C object needs. */
typedef struct _arena {
    uint32_t desc_idx;              // which of k_block_descs the arena belongs to
    uint32_t cnt;                   // free blocks, or pages if large
    int large;
} __attribute__((aligned(16))) arena;

#define DESC_CNT 7                  // Number of descriptors 16 ~ 1024

void mem_init(void);                // from boot_info's memory regions
void mem_stats(uint32_t* kernel_free_pages, uint32_t* user_free_pages);
void block_desc_init(mem_block_desc* desc_array);

/* Physical pages ("frames"), zeroed. 0 if the pool is empty. A user frame
 * counts its mappings: alloc_frame makes one, frame_share adds one, and
 * free_frame drops one, freeing the frame with the last. */
paddr_t alloc_frame(enum pool_flags pf);
void frame_share(paddr_t pa);
void free_frame(paddr_t pa);

/* Physically contiguous kernel pages, zeroed, at their direct-map address.
 * NULL if there aren't enough. */
void* get_kernel_pages(uint32_t pg_cnt);
void* get_kernel_pages_aligned(uint32_t pg_cnt, uint32_t align);  // align: pages, a power of two
void free_kernel_pages(void* vaddr, uint32_t pg_cnt);

/* Kernel memory, the same in every address space. Use it for anything
 * shared between processes or that outlives the calling syscall. */
void* kmalloc(size_t size);
void kfree(void* ptr);

/* User pages of a process (t->pgdir != NULL). va is page aligned. */
bool user_page_add(struct task_struct* t, uintptr_t va);      // map a new zeroed page; false if no memory
void user_page_remove(struct task_struct* t, uintptr_t va);   // unmap and free, if mapped
bool user_page_present(struct task_struct* t, uintptr_t va);
void user_pages_release(struct task_struct* t);     // all of them, and the page tables
bool user_pages_share(struct task_struct* from, struct task_struct* to);   // fork: copy-on-write; false if out of memory

uintptr_t sys_brk(uintptr_t new_brk);

/* A page fault in user mode at addr (a write if write): true if it's
 * handled and the program can carry on, e.g. its stack grew a page or got
 * its own copy of a copy-on-write page; false if it touched memory it
 * doesn't have. With no memory left for the page, the program is killed
 * here (init waits instead). Call it with interrupts on. */
bool user_page_fault(uintptr_t addr, bool write);

/* Checks for pointers that syscalls get from user programs: memory the
 * kernel will read, and memory it will write (copy-on-write pages in it
 * get copied first). */
bool user_range_ok(const void* ptr, size_t len);
bool user_range_writable(void* ptr, size_t len);
bool user_str_ok(const char* str, size_t max_len);

#endif
