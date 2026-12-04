/* aarch64 page tables: 4 KB granule, four levels (0-3), 48-bit virtual
 * addresses (kernel/mmu.h's interface).
 *
 * TTBR1 holds the kernel's tables, built once at boot (mmu_init): the
 * direct map of RAM and the devices' registers at PHYS_MAP_BASE + their
 * physical address, and the kernel image at KERNEL_VIRT_BASE. Every
 * address space shares them. TTBR0 holds a process's user space: its own
 * tables, or an empty one for kernel threads. Tables are reached through
 * the direct map, so any address space can be edited without switching to
 * it.
 */
#include <system.h>
#include <lib/debug.h>
#include <arch/cpu.h>
#include <arch/mmu.h>
#include <arch/board.h>
#include <kernel/memory.h>
#include <kernel/thread.h>

#define DESC_VALID      (1UL << 0)
#define DESC_TABLE      (1UL << 1)      // levels 0-2: a table (else a block)
#define DESC_PAGE       (1UL << 1)      // level 3: a page
#define ATTR_IDX(n)     ((uint64_t)(n) << 2)
#define AP_KERNEL       (0UL << 6)      // EL1 read/write, EL0 nothing
#define AP_USER         (1UL << 6)      // EL1 and EL0 read/write
#define AP_USER_RO      (3UL << 6)      // EL1 and EL0 read only
#define AP_MASK         (3UL << 6)
#define SH_INNER        (3UL << 8)
#define AF              (1UL << 10)     // accessed: else the first access faults
#define NG              (1UL << 11)     // not global: per address space
#define PXN             (1UL << 53)     // EL1 may not execute
#define UXN             (1UL << 54)     // EL0 may not execute
#define SW_COW          (1UL << 55)     // software use: a copy-on-write page
#define ADDR_MASK       0x0000fffffffff000UL

/* MAIR_EL1 attribute indices */
#define MAIR_NORMAL     0               // 0xff: write-back cacheable
#define MAIR_DEVICE     1               // 0x00: Device-nGnRnE
#define MAIR_VALUE      0x00ffUL

#define NORMAL          (DESC_VALID | ATTR_IDX(MAIR_NORMAL) | SH_INNER | AF)
#define KERNEL_DATA     (NORMAL | AP_KERNEL | PXN | UXN)
#define KERNEL_CODE     (NORMAL | AP_KERNEL | UXN)
#define DEVICE          (DESC_VALID | ATTR_IDX(MAIR_DEVICE) | AF | AP_KERNEL | PXN | UXN)
#define USER_PAGE       (NORMAL | DESC_PAGE | NG | PXN)     // plus AP_USER or AP_USER_RO

#define BLOCK_SIZE      (2UL << 20)     // a level-2 block
#define ENTRIES         512
#define USER_L0_ENTRIES 256             // 256 x 512 GB = USER_SPACE_END

uintptr_t phys_map_base;
uintptr_t kernel_phys_base;

extern char __kernel_start[], __kernel_end[];   // kernel.ld

static paddr_t kernel_l0;               // TTBR1
/* TTBR0 of kernel threads: no user space. */
static uint64_t empty_l0[ENTRIES] __attribute__((aligned(4096)));

typedef paddr_t table_alloc(void);

static unsigned idx(uintptr_t va, int level) {
    return (va >> (39 - 9 * level)) & (ENTRIES - 1);
}

/* The entry for va at `level` in the tree at root, creating the tables
 * above it with alloc (which returns zeroed pages) unless alloc is NULL.
 * NULL if a table is missing, or a block maps va. */
static uint64_t* walk(uint64_t* root, uintptr_t va, int level, table_alloc* alloc) {
    uint64_t* table = root;
    int l;
    for (l = 0; l < level; l++) {
        uint64_t* e = &table[idx(va, l)];
        if (!(*e & DESC_VALID)) {
            paddr_t pa = alloc ? alloc() : 0;
            if (pa == 0) {
                return NULL;
            }
            *e = pa | DESC_VALID | DESC_TABLE;
        } else if (!(*e & DESC_TABLE)) {
            return NULL;
        }
        table = phys_to_virt(*e & ADDR_MASK);
    }
    return &table[idx(va, level)];
}

static void tlb_flush_all(void) {
    __asm__ __volatile__ ("dsb ishst; tlbi vmalle1is; dsb ish; isb" : : : "memory");
}

// ---------------------------------------------------------------- boot --

/* Page tables before the page allocator exists: pages taken from the
 * end of the largest usable region, which then shrinks. */
static struct limine_memmap_entry* early_region;
static uint64_t early_end;

static paddr_t early_alloc(void) {
    if (early_end - PG_SIZE < early_region->base) {
        PANIC("mmu_init: out of memory for page tables");
    }
    early_end -= PG_SIZE;
    memset(phys_to_virt(early_end), 0, PG_SIZE);
    return early_end;
}

/* Map [va, va + len) to [pa, ...) in the kernel's tables, with 2 MB blocks
 * where they fit. */
static void map_range(uintptr_t va, paddr_t pa, uint64_t len, uint64_t attrs) {
    uint64_t* root = phys_to_virt(kernel_l0);
    while (len > 0) {
        bool block = va % BLOCK_SIZE == 0 && pa % BLOCK_SIZE == 0 && len >= BLOCK_SIZE;
        uint64_t* e = walk(root, va, block ? 2 : 3, early_alloc);
        if (e == NULL) {
            PANIC("map_range: overlaps a block");
        }
        if (block) {
            *e = pa | attrs;    // bit 1 clear: a block
            va += BLOCK_SIZE;
            pa += BLOCK_SIZE;
            len -= BLOCK_SIZE;
        } else {
            *e = pa | attrs | DESC_PAGE;
            va += PG_SIZE;
            pa += PG_SIZE;
            len -= PG_SIZE < len ? PG_SIZE : len;
        }
    }
}

// a device's registers, in whole pages (virtio transports share pages)
static void map_device(const struct board_device* d) {
    paddr_t start = d->base & ~(paddr_t)(PG_SIZE - 1);
    paddr_t end = DIV_ROUND_UP(d->base + d->size, PG_SIZE) * PG_SIZE;
    map_range(phys_map_base + start, start, end - start, DEVICE);
}

static bool in_direct_map(uint64_t type) {
    return type == LIMINE_MEMMAP_USABLE
           || type == LIMINE_MEMMAP_BOOTLOADER_RECLAIMABLE
           || type == LIMINE_MEMMAP_EXECUTABLE_AND_MODULES;
}

static void set_tcr(void) {
    uint64_t pa_range = read_sysreg(id_aa64mmfr0_el1) & 0xf;
    if (pa_range > 5) {
        pa_range = 5;   // 48 bits: as far as 4 KB pages with 4 levels go
    }
    uint64_t tcr = 16                   // T0SZ: 48-bit user space
                 | (1UL << 8)           // IRGN0: write-back
                 | (1UL << 10)          // ORGN0
                 | (3UL << 12)          // SH0: inner shareable
                 | (0UL << 14)          // TG0: 4 KB
                 | (16UL << 16)         // T1SZ: 48-bit kernel half
                 | (1UL << 24)          // IRGN1
                 | (1UL << 26)          // ORGN1
                 | (3UL << 28)          // SH1
                 | (2UL << 30)          // TG1: 4 KB
                 | (pa_range << 32);    // IPS
    write_sysreg(tcr, tcr_el1);
}

void mmu_init(struct limine_memmap_response* memmap) {
    uint64_t i, n = memmap->entry_count;

    // the largest usable region feeds the early allocator
    for (i = 0; i < n; i++) {
        struct limine_memmap_entry* e = memmap->entries[i];
        if (e->type == LIMINE_MEMMAP_USABLE
                && (early_region == NULL || e->length > early_region->length)) {
            early_region = e;
        }
    }
    if (early_region == NULL) {
        PANIC("mmu_init: no usable memory");
    }
    early_end = early_region->base + early_region->length;
    kernel_l0 = early_alloc();

    for (i = 0; i < n; i++) {
        struct limine_memmap_entry* e = memmap->entries[i];
        if (in_direct_map(e->type)) {
            map_range(phys_map_base + e->base, e->base, e->length, KERNEL_DATA);
        }
    }
    map_device(&board.uart);
    map_device(&board.gicd);
    map_device(&board.gicc);
    for (i = 0; i < board.virtio_count; i++) {
        map_device(&board.virtio[i]);
    }
    map_range(KERNEL_VIRT_BASE, kernel_phys_base,
              (uintptr_t)__kernel_end - (uintptr_t)__kernel_start, KERNEL_CODE);

    /* Switch. The kernel's code and stack are mapped the same way in
     * Limine's tables and ours, so execution carries on. */
    write_sysreg(MAIR_VALUE, mair_el1);
    set_tcr();
    __asm__ __volatile__ ("isb");
    write_sysreg(kernel_l0, ttbr1_el1);
    write_sysreg(virt_to_phys(empty_l0), ttbr0_el1);
    __asm__ __volatile__ ("isb");
    tlb_flush_all();

    // the usable memory left, for the page allocator
    boot_info.mem_region_count = 0;
    for (i = 0; i < n && boot_info.mem_region_count < BOOT_MAX_MEM_REGIONS; i++) {
        struct limine_memmap_entry* e = memmap->entries[i];
        uint64_t base = e->base, end = e->base + e->length;
        if (e->type != LIMINE_MEMMAP_USABLE) {
            continue;
        }
        if (e == early_region) {
            end = early_end;
        }
        base = DIV_ROUND_UP(base, PG_SIZE) * PG_SIZE;
        end = end / PG_SIZE * PG_SIZE;
        if (end > base) {
            struct mem_region* r = &boot_info.mem_regions[boot_info.mem_region_count++];
            r->base = base;
            r->len = end - base;
        }
    }
}

// ----------------------------------------------------- address spaces --

static paddr_t table_frame(void) {
    return alloc_frame(PF_KERNEL);  // zeroed
}

static bool pgd_active(pgd_t* pgd) {
    return (read_sysreg(ttbr0_el1) & ADDR_MASK) == virt_to_phys(pgd);
}

pgd_t* arch_pgd_create(void) {
    paddr_t pa = table_frame();
    return pa ? phys_to_virt(pa) : NULL;
}

// free the tables under `table` (at `level`), not the pages they map
static void free_tables(uint64_t* table, int level, unsigned count) {
    unsigned i;
    for (i = 0; i < count; i++) {
        if ((table[i] & DESC_VALID) && (table[i] & DESC_TABLE) && level < 3) {
            paddr_t pa = table[i] & ADDR_MASK;
            free_tables(phys_to_virt(pa), level + 1, ENTRIES);
            free_frame(pa);
        }
        table[i] = 0;
    }
}

void arch_pgd_free_user(pgd_t* pgd) {
    free_tables((uint64_t*)pgd, 0, USER_L0_ENTRIES);
    if (pgd_active(pgd)) {
        tlb_flush_all();
    }
}

void arch_pgd_destroy(pgd_t* pgd) {
    ASSERT(!pgd_active(pgd));
    arch_pgd_free_user(pgd);
    free_frame(virt_to_phys(pgd));
}

static uint64_t pte_bits(unsigned flags) {
    return USER_PAGE | ((flags & UPAGE_WRITE) ? AP_USER : AP_USER_RO)
           | ((flags & UPAGE_COW) ? SW_COW : 0);
}

static unsigned pte_flags(uint64_t pte) {
    return ((pte & AP_MASK) == AP_USER ? UPAGE_WRITE : 0) | ((pte & SW_COW) ? UPAGE_COW : 0);
}

static void tlb_flush_page(uintptr_t va) {
    __asm__ __volatile__ ("dsb ishst; tlbi vaae1is, %0; dsb ish; isb"
                          : : "r" (va >> 12) : "memory");
}

bool arch_map_user_page(pgd_t* pgd, uintptr_t va, paddr_t pa, unsigned flags) {
    ASSERT(va < USER_SPACE_END && va % PG_SIZE == 0 && pa % PG_SIZE == 0);
    uint64_t* pte = walk((uint64_t*)pgd, va, 3, table_frame);
    if (pte == NULL) {
        return false;
    }
    if (*pte & DESC_VALID) {
        PANIC("arch_map_user_page: already mapped");
    }
    *pte = pa | pte_bits(flags);
    /* exec writes to the page right away: the table write must be seen
     * by the walker (dsb) before our next accesses are translated (isb). */
    __asm__ __volatile__ ("dsb ishst; isb" : : : "memory");
    return true;
}

paddr_t arch_unmap_user_page(pgd_t* pgd, uintptr_t va) {
    uint64_t* pte = walk((uint64_t*)pgd, va, 3, NULL);
    if (pte == NULL || !(*pte & DESC_VALID)) {
        return 0;
    }
    paddr_t pa = *pte & ADDR_MASK;
    *pte = 0;
    tlb_flush_page(va);
    return pa;
}

paddr_t arch_user_page(pgd_t* pgd, uintptr_t va, unsigned* flags) {
    if (va >= USER_SPACE_END) {
        return 0;
    }
    uint64_t* pte = walk((uint64_t*)pgd, va, 3, NULL);
    if (pte == NULL || !(*pte & DESC_VALID) || !(*pte & AP_USER)) {   // AP_USER: EL0 may read
        return 0;
    }
    if (flags != NULL) {
        *flags = pte_flags(*pte);
    }
    return *pte & ADDR_MASK;
}

void arch_set_user_page_flags(pgd_t* pgd, uintptr_t va, unsigned flags) {
    uint64_t* pte = walk((uint64_t*)pgd, va, 3, NULL);
    ASSERT(pte != NULL && (*pte & DESC_VALID));
    *pte = (*pte & ADDR_MASK) | pte_bits(flags);
    tlb_flush_page(va);
}

static bool walk_level(uint64_t* table, int level, uintptr_t base, unsigned count,
                       user_page_fn* fn, void* arg) {
    unsigned i;
    for (i = 0; i < count; i++) {
        uint64_t e = table[i];
        if (!(e & DESC_VALID)) {
            continue;
        }
        uintptr_t va = base + ((uintptr_t)i << (39 - 9 * level));
        if (level == 3) {
            if (!fn(va, e & ADDR_MASK, pte_flags(e), arg)) {
                return false;
            }
        } else if (e & DESC_TABLE) {
            if (!walk_level(phys_to_virt(e & ADDR_MASK), level + 1, va, ENTRIES, fn, arg)) {
                return false;
            }
        }
    }
    return true;
}

bool arch_walk_user_pages(pgd_t* pgd, user_page_fn* fn, void* arg) {
    return walk_level((uint64_t*)pgd, 0, 0, USER_L0_ENTRIES, fn, arg);
}

/* No ASIDs: switching user space flushes the TLB. */
void arch_switch_mm(struct task_struct* next) {
    paddr_t l0 = next->pgdir ? virt_to_phys(next->pgdir) : virt_to_phys(empty_l0);
    if ((read_sysreg(ttbr0_el1) & ADDR_MASK) == l0) {
        return;
    }
    write_sysreg(l0, ttbr0_el1);
    __asm__ __volatile__ ("isb");
    tlb_flush_all();
}
