#include <stdio.h>
#include <string.h>
#include <unistd.h>

uint32_t printf(const char* fmt, ...) {
    char buf[1024];
    va_list args;

    memset(buf, 0, sizeof(buf));
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    return write(FD_STDOUT, buf, strlen(buf));
}

int32_t dprintf(int32_t fd, const char* fmt, ...) {
    char buf[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    return write(fd, buf, strlen(buf));
}
