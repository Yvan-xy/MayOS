#include <system.h>
#include <arch/gdt.h>
#include <arch/segment.h>


// TSS Struct
typedef struct _TSS {
    uint32_t backlink;
    uint32_t *esp0;
    uint32_t ss0;
    uint32_t *esp1;
    uint32_t ss1;
    uint32_t *esp2;
    uint32_t ss2;
    uint32_t cr3;
    uint32_t (*eip)(void);
    uint32_t eflags;
    uint32_t eax;
    uint32_t ecx;
    uint32_t edx;
    uint32_t ebx;
    uint32_t esp;
    uint32_t ebp;
    uint32_t esi;
    uint32_t edi;
    uint32_t es;
    uint32_t cs;
    uint32_t ss;
    uint32_t ds;
    uint32_t fs;
    uint32_t gs;
    uint32_t ldt;
    uint16_t trace;     // offset 0x64
    uint16_t io_base;   // offset 0x66: where the CPU reads the I/O map base
} TSS, *PTSS;
static TSS tss;

/* Update tss as thread's r0 esp */
void update_tss_esp(struct task_struct* pthread) {
    tss.esp0 = (uint32_t*)((uintptr_t)pthread + KSTACK_SIZE);
}

// create GDT
static struct gdt_desc make_gdt_desc(uint32_t *desc_addr, uint32_t limit,
                                     uint8_t attr_low, uint8_t attr_high) {
    uint32_t desc_base = (uint32_t)desc_addr;
    struct gdt_desc desc;
    desc.limit_low_word = limit & 0x0000ffff;
    desc.base_low_word = desc_base & 0x0000ffff;
    desc.base_mid_byte = ((desc_base & 0x00ff0000) >> 16);
    desc.attr_low_byte = (uint8_t)(attr_low);
    desc.limit_high_attr_high =
        (((limit & 0x000f0000) >> 16) + (uint8_t)(attr_high));
    desc.base_high_byte = desc_base >> 24;
    return desc;
}

/* The kernel's GDT. The selectors in system.h index it:
 * 1 kernel code, 2 kernel data, 4 TSS, 5 user code, 6 user data (3 was the
 * boot loader's video segment and stays empty). */
#define GDT_ENTRIES 7
static struct gdt_desc gdt[GDT_ENTRIES];

struct gdt_ptr {
    uint16_t limit;
    uint32_t base;
} __attribute__((packed));

#define GDT_CODE_ATTR_LOW_DPL0 ((DESC_P << 7) + (DESC_DPL_0 << 5) + (DESC_S_CODE << 4) + DESC_TYPE_CODE)
#define GDT_DATA_ATTR_LOW_DPL0 ((DESC_P << 7) + (DESC_DPL_0 << 5) + (DESC_S_DATA << 4) + DESC_TYPE_DATA)

/* Load the kernel's own GDT and TSS, replacing the boot loader's GDT: flat
 * 4 GB code and data segments for ring 0 and ring 3, and the TSS that gives
 * the kernel stack (esp0) for traps from ring 3. */
void gdt_init(void) {
    uint32_t tss_size = sizeof(tss);
    memset(&tss, 0, tss_size);
    tss.ss0 = SELECTOR_K_STACK;
    /* An I/O map base at or past the TSS limit means "no I/O bitmap": with
     * IOPL 0, every in/out in ring 3 raises #GP. */
    tss.io_base = tss_size;

    memset(gdt, 0, sizeof(gdt));
    gdt[1] = make_gdt_desc((uint32_t*)0, 0xfffff, GDT_CODE_ATTR_LOW_DPL0, GDT_ATTR_HIGH);
    gdt[2] = make_gdt_desc((uint32_t*)0, 0xfffff, GDT_DATA_ATTR_LOW_DPL0, GDT_ATTR_HIGH);
    gdt[4] = make_gdt_desc((uint32_t*)&tss, tss_size - 1, TSS_ATTR_LOW, TSS_ATTR_HIGH);
    gdt[5] = make_gdt_desc((uint32_t*)0, 0xfffff, GDT_CODE_ATTR_LOW_DPL3, GDT_ATTR_HIGH);
    gdt[6] = make_gdt_desc((uint32_t*)0, 0xfffff, GDT_DATA_ATTR_LOW_DPL3, GDT_ATTR_HIGH);

    struct gdt_ptr ptr = { sizeof(gdt) - 1, (uint32_t)(uintptr_t)gdt };
    asm volatile("lgdt %0" : : "m"(ptr));

    // reload every segment register from the new table
    asm volatile("ljmp %0, $1f\n1:" : : "i"(SELECTOR_K_CODE));
    asm volatile("mov %w0, %%ds\n"
                 "mov %w0, %%es\n"
                 "mov %w0, %%fs\n"
                 "mov %w0, %%gs\n"
                 "mov %w0, %%ss" : : "r"(SELECTOR_K_DATA));
    asm volatile("ltr %w0" : : "r"(SELECTOR_TSS));
}
