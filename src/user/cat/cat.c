/* cat [file...]: print the files, or stdin (e.g. from a pipe) if none. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define BUF_SIZE 1024

static char buf[BUF_SIZE];

// copy fd to stdout until its end: 0, or -1 if a read or write fails
static int copy(int32_t fd) {
    int32_t n;
    while ((n = read(fd, buf, BUF_SIZE)) > 0) {
        if (write(1, buf, n) != n) {
            return -1;
        }
    }
    return n == 0 ? 0 : -1;
}

int main(int argc, char* argv[]) {
    if (argc == 1) {
        return copy(0);
    }
    int status = 0, i;
    for (i = 1; i < argc; i++) {
        char path[512] = {0};
        if (argv[i][0] != '/') {    // the kernel takes absolute paths only
            getcwd(path, sizeof(path));
            if (strlen(path) + 1 + strlen(argv[i]) >= sizeof(path)) {
                dprintf(2, "cat: %s: path too long\n", argv[i]);
                status = -1;
                continue;
            }
            if (strcmp(path, "/") != 0) {
                strcat(path, "/");
            }
            strcat(path, argv[i]);
        } else if (strlen(argv[i]) < sizeof(path)) {
            strcpy(path, argv[i]);
        } else {
            dprintf(2, "cat: %s: path too long\n", argv[i]);
            status = -1;
            continue;
        }
        int32_t fd = open(path, O_RDONLY);
        if (fd == -1) {
            dprintf(2, "cat: cannot open %s\n", argv[i]);
            status = -1;
            continue;
        }
        if (copy(fd) == -1) {
            status = -1;
        }
        close(fd);
    }
    return status;
}
