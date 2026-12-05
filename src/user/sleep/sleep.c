/* sleep SECONDS: wait that long, e.g. sleep 2 or sleep 0.5 (to the
 * millisecond). */
#include <stdio.h>
#include <unistd.h>

// "N" or "N.FFF" seconds in milliseconds; -1 if it isn't one
static int32_t parse_ms(const char* s) {
    uint32_t ms = 0, scale = 1000;
    if (*s == 0) {
        return -1;
    }
    for (; *s >= '0' && *s <= '9'; s++) {
        if (ms > 100u * 1000 * 1000) {      // more than msleep's limit, 10^9
            return -1;
        }
        ms = ms * 10 + (*s - '0') * 1000;
    }
    if (*s == '.') {
        for (s++; *s >= '0' && *s <= '9'; s++) {
            scale /= 10;
            ms += (*s - '0') * scale;
        }
    }
    return *s == 0 ? (int32_t)ms : -1;
}

int main(int argc, char* argv[]) {
    int32_t ms = argc == 2 ? parse_ms(argv[1]) : -1;
    if (ms == -1) {
        dprintf(2, "usage: sleep SECONDS\n");
        return 1;
    }
    msleep(ms);
    return 0;
}
