#ifndef MAY_LIB_FDT_H
#define MAY_LIB_FDT_H

/* Reading a flattened device tree (lib/fdt.c), the format firmware and
 * boot loaders use to describe a board: a tree of nodes with properties,
 * all big-endian. Only what drivers need: walking the nodes, matching
 * "compatible", reading "reg" and "interrupts". */

#include <stdint.h>
#include <stdbool.h>

struct fdt_node {
    const void* fdt;
    uint32_t props;         // offset of its first property in the structure block
    const char* name;       // e.g. "pl011@9000000"
    int depth;              // the root is 0
    uint32_t addr_cells;    // the parent's #address-cells: the size of a reg address
    uint32_t size_cells;    // the parent's #size-cells
};

/* Called for every node, parents before children, until it returns false. */
typedef bool fdt_node_fn(const struct fdt_node* node, void* arg);

bool fdt_valid(const void* fdt);
void fdt_walk(const void* fdt, fdt_node_fn* fn, void* arg);

/* A property's value and length; NULL if the node doesn't have it. */
const void* fdt_prop(const struct fdt_node* node, const char* name, uint32_t* len);
uint32_t fdt_cell(const void* value, uint32_t index);      // the index'th big-endian u32

bool fdt_compatible(const struct fdt_node* node, const char* compat);
bool fdt_enabled(const struct fdt_node* node);              // no "status", or "okay"

/* The index'th (address, size) pair of "reg"; false if there isn't one. */
bool fdt_reg(const struct fdt_node* node, uint32_t index, uint64_t* addr, uint64_t* size);

/* The index'th interrupt in "interrupts" into out[0..cells-1], cells being
 * the interrupt controller's #interrupt-cells; false if there isn't one. */
bool fdt_interrupt(const struct fdt_node* node, uint32_t index, uint32_t cells, uint32_t* out);

#endif
