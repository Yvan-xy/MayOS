/* A flattened device tree reader (Devicetree Specification, chapter 5).
 * The blob is trusted to be well formed only up to its header's sizes. */
#include <system.h>
#include <lib/fdt.h>

#define FDT_MAGIC       0xd00dfeed
#define FDT_BEGIN_NODE  1
#define FDT_END_NODE    2
#define FDT_PROP        3
#define FDT_NOP         4
#define FDT_END         9
#define MAX_DEPTH       16

struct fdt_header {
    uint32_t magic;
    uint32_t totalsize;
    uint32_t off_dt_struct;
    uint32_t off_dt_strings;
    uint32_t off_mem_rsvmap;
    uint32_t version;
    uint32_t last_comp_version;
    uint32_t boot_cpuid_phys;
    uint32_t size_dt_strings;
    uint32_t size_dt_struct;
};

static uint32_t be32(const void* p) {
    const uint8_t* b = p;
    return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}

uint32_t fdt_cell(const void* value, uint32_t index) {
    return be32((const uint8_t*)value + 4 * index);
}

static const struct fdt_header* header(const void* fdt) {
    return fdt;
}

static const uint8_t* structs(const void* fdt) {
    return (const uint8_t*)fdt + be32(&header(fdt)->off_dt_struct);
}

static uint32_t struct_size(const void* fdt) {
    return be32(&header(fdt)->size_dt_struct);
}

static const char* strings(const void* fdt) {
    return (const char*)fdt + be32(&header(fdt)->off_dt_strings);
}

bool fdt_valid(const void* fdt) {
    return fdt != NULL && be32(&header(fdt)->magic) == FDT_MAGIC
           && be32(&header(fdt)->last_comp_version) <= 17
           && be32(&header(fdt)->version) >= 16;
}

static uint32_t align4(uint32_t off) {
    return (off + 3) & ~3u;
}

/* Calls fn(name, value, len) for each property from offset off; returns
 * the offset after them. */
typedef bool prop_fn(const char* name, const void* value, uint32_t len, void* arg);

static uint32_t each_prop(const void* fdt, uint32_t off, prop_fn* fn, void* arg) {
    const uint8_t* s = structs(fdt);
    uint32_t end = struct_size(fdt);
    while (off + 4 <= end) {
        uint32_t token = be32(s + off);
        if (token == FDT_NOP) {
            off += 4;
        } else if (token == FDT_PROP) {
            uint32_t len = be32(s + off + 4);
            const char* name = strings(fdt) + be32(s + off + 8);
            if (fn != NULL && !fn(name, s + off + 12, len, arg)) {
                fn = NULL;  // found: skip the rest without looking
            }
            off = align4(off + 12 + len);
        } else {
            break;
        }
    }
    return off;
}

struct cells {
    uint32_t addr, size;
};

static bool find_cells(const char* name, const void* value, uint32_t len, void* arg) {
    struct cells* c = arg;
    if (len == 4 && !strcmp(name, "#address-cells")) {
        c->addr = be32(value);
    } else if (len == 4 && !strcmp(name, "#size-cells")) {
        c->size = be32(value);
    }
    return true;
}

void fdt_walk(const void* fdt, fdt_node_fn* fn, void* arg) {
    if (!fdt_valid(fdt)) {
        return;
    }
    const uint8_t* s = structs(fdt);
    uint32_t end = struct_size(fdt);
    struct cells cells[MAX_DEPTH + 1];
    cells[0].addr = 2;      // the spec's defaults, for the root's reg
    cells[0].size = 1;
    int depth = 0;
    uint32_t off = 0;

    while (off + 4 <= end) {
        uint32_t token = be32(s + off);
        if (token == FDT_BEGIN_NODE) {
            struct fdt_node node;
            node.fdt = fdt;
            node.name = (const char*)s + off + 4;
            node.depth = depth;
            node.addr_cells = cells[depth].addr;
            node.size_cells = cells[depth].size;
            off = align4(off + 4 + strlen(node.name) + 1);
            node.props = off;
            if (depth < MAX_DEPTH) {    // what this node's children's reg looks like
                cells[depth + 1].addr = 2;
                cells[depth + 1].size = 1;
                each_prop(fdt, off, find_cells, &cells[depth + 1]);
            }
            if (!fn(&node, arg)) {
                return;
            }
            off = each_prop(fdt, off, NULL, NULL);
            if (++depth > MAX_DEPTH) {
                return;     // deeper than any real board
            }
        } else if (token == FDT_END_NODE) {
            if (--depth < 0) {
                return;
            }
            off += 4;
        } else if (token == FDT_NOP) {
            off += 4;
        } else if (token == FDT_PROP) {
            off = each_prop(fdt, off, NULL, NULL);
        } else {    // FDT_END, or something we don't understand
            return;
        }
    }
}

struct prop_search {
    const char* name;
    const void* value;
    uint32_t len;
};

static bool match_prop(const char* name, const void* value, uint32_t len, void* arg) {
    struct prop_search* ps = arg;
    if (strcmp(name, ps->name) != 0) {
        return true;
    }
    ps->value = value;
    ps->len = len;
    return false;
}

const void* fdt_prop(const struct fdt_node* node, const char* name, uint32_t* len) {
    struct prop_search ps = {name, NULL, 0};
    each_prop(node->fdt, node->props, match_prop, &ps);
    if (len != NULL) {
        *len = ps.len;
    }
    return ps.value;
}

/* "compatible" is a list of NUL-terminated strings. */
bool fdt_compatible(const struct fdt_node* node, const char* compat) {
    uint32_t len;
    const char* list = fdt_prop(node, "compatible", &len);
    uint32_t off = 0;
    while (list != NULL && off < len) {
        if (!strcmp(list + off, compat)) {
            return true;
        }
        off += strlen(list + off) + 1;
    }
    return false;
}

bool fdt_enabled(const struct fdt_node* node) {
    const char* status = fdt_prop(node, "status", NULL);
    return status == NULL || !strcmp(status, "okay") || !strcmp(status, "ok");
}

static uint64_t read_cells(const void* p, uint32_t n) {
    uint64_t v = 0;
    uint32_t i;
    for (i = 0; i < n; i++) {
        v = v << 32 | fdt_cell(p, i);
    }
    return v;
}

bool fdt_reg(const struct fdt_node* node, uint32_t index, uint64_t* addr, uint64_t* size) {
    uint32_t len;
    const uint8_t* reg = fdt_prop(node, "reg", &len);
    uint32_t entry = 4 * (node->addr_cells + node->size_cells);
    if (reg == NULL || entry == 0 || node->addr_cells > 2 || node->size_cells > 2
            || (index + 1) * entry > len) {
        return false;
    }
    reg += index * entry;
    *addr = read_cells(reg, node->addr_cells);
    *size = read_cells(reg + 4 * node->addr_cells, node->size_cells);
    return true;
}

bool fdt_interrupt(const struct fdt_node* node, uint32_t index, uint32_t cells, uint32_t* out) {
    uint32_t len, i;
    const uint8_t* irqs = fdt_prop(node, "interrupts", &len);
    if (irqs == NULL || cells == 0 || (index + 1) * 4 * cells > len) {
        return false;
    }
    for (i = 0; i < cells; i++) {
        out[i] = fdt_cell(irqs, index * cells + i);
    }
    return true;
}
