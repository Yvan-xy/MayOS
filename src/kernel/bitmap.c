#include <lib/debug.h>
#include <system.h>
#include <kernel/bitmap.h>

/* Set all bit to zero */
void bitmap_init(bitmap* btmp) {
    memset(btmp->bits, 0, btmp->bitmap_bytes_len);
}

/*
    Check if idx bit is 1.
    if is 1 return true, else return 0
*/
uint8_t bitmap_scan_test(bitmap* btmp, uint32_t bit_idx) {
    uint32_t bit_odd  = bit_idx % 8;    // left bit
    uint32_t byte_idx = bit_idx / 8;    // byte index
    return (btmp->bits[byte_idx] & (BITMAP_MASK << bit_odd));
}

/*
    Find cnt consecutive zero bits, looking from bit start_bit onwards.
    return the index of the first of them if success,
    return -1 if fail
*/
int bitmap_scan(bitmap* btmp, uint32_t cnt, uint32_t start_bit) {
    ASSERT(cnt > 0);
    uint32_t total = btmp->bitmap_bytes_len * 8;
    uint32_t run = 0;   // length of the current run of zero bits
    uint32_t idx = start_bit;

    while (idx < total) {
        // skip full bytes while not inside a run
        if (run == 0 && idx % 8 == 0 && btmp->bits[idx / 8] == 0xff) {
            idx += 8;
            continue;
        }
        if (bitmap_scan_test(btmp, idx)) {
            run = 0;
        } else if (++run == cnt) {
            return idx - cnt + 1;
        }
        idx++;
    }
    return -1;
}

void bitmap_set(bitmap* btmp, uint32_t bit_idx, int8_t value) {
    ASSERT((value == 0) || (value == 1));
    uint32_t bit_odd  = bit_idx % 8;
    uint32_t byte_idx = bit_idx / 8;

    if (value) {
        btmp->bits[byte_idx] |=  (BITMAP_MASK << bit_odd);
    } else {
        btmp->bits[byte_idx] &= ~(BITMAP_MASK << bit_odd);
    }
}
