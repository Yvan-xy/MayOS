/* malloc and free on top of sbrk: a first-fit free list of blocks, kept in
 * address order so that free can merge neighbours (as in K&R, 8.7).
 *
 * Every block starts with a Header; sizes are counted in Header units, so
 * the memory malloc returns is 8-byte aligned. Freed memory is reused but
 * never given back to the kernel.
 */
#include <stddef.h>
#include <stdlib.h>
#include <unistd.h>

typedef union header {
    struct {
        union header* next;     // next free block (free blocks only)
        uint32_t size;          // block size in Header units, header included
    } s;
    long long align;            // forces 8-byte alignment
} Header;

#define MIN_GROW 512            // grow the heap by at least 4 KB at a time
/* Larger requests can't fit in user space anyway; refusing them keeps the
 * unit count and sbrk's (signed) argument from overflowing. */
#define MAX_ALLOC 0x40000000

static Header base;             // empty block that starts the circular list
static Header* freep = NULL;    // where the last search ended

static Header* morecore(uint32_t nunits) {
    if (nunits < MIN_GROW) {
        nunits = MIN_GROW;
    }
    char* cp = sbrk(nunits * sizeof(Header));
    if (cp == (char*)-1) {
        return NULL;
    }
    Header* up = (Header*)cp;
    up->s.size = nunits;
    free(up + 1);
    return freep;
}

void* malloc(uint32_t nbytes) {
    if (nbytes == 0 || nbytes > MAX_ALLOC) {
        return NULL;
    }
    uint32_t nunits = (nbytes + sizeof(Header) - 1) / sizeof(Header) + 1;
    if (freep == NULL) {
        base.s.next = freep = &base;
        base.s.size = 0;
    }

    Header* prev = freep;
    Header* p;
    for (p = prev->s.next; ; prev = p, p = p->s.next) {
        if (p->s.size >= nunits) {
            if (p->s.size == nunits) {      // exact fit: unlink it
                prev->s.next = p->s.next;
            } else {                        // hand out the tail end
                p->s.size -= nunits;
                p += p->s.size;
                p->s.size = nunits;
            }
            freep = prev;
            return (void*)(p + 1);
        }
        if (p == freep) {                   // wrapped around: ask for more
            p = morecore(nunits);
            if (p == NULL) {
                return NULL;
            }
        }
    }
}

void free(void* ap) {
    if (ap == NULL) {
        return;
    }
    Header* bp = (Header*)ap - 1;
    Header* p;

    // find p with p < bp < p->next, or the end of the arena
    for (p = freep; !(bp > p && bp < p->s.next); p = p->s.next) {
        if (p >= p->s.next && (bp > p || bp < p->s.next)) {
            break;
        }
    }

    if (bp + bp->s.size == p->s.next) {     // merge with the next block
        bp->s.size += p->s.next->s.size;
        bp->s.next = p->s.next->s.next;
    } else {
        bp->s.next = p->s.next;
    }
    if (p + p->s.size == bp) {              // merge with the previous block
        p->s.size += bp->s.size;
        p->s.next = bp->s.next;
    } else {
        p->s.next = bp;
    }
    freep = p;
}
