#ifndef MAY_FS_PIPE_H
#define MAY_FS_PIPE_H

/* Pipes (fs/pipe.c): a buffer between a write end and a read end. Reading
 * waits while it is empty and gives 0 once the write end is closed;
 * writing waits while it is full and fails once the read end is closed. */

#include <stdint.h>
#include <stdbool.h>

struct pipe;

struct pipe* pipe_create(void);                     // both ends open; NULL if out of memory
int32_t pipe_read(struct pipe* p, void* buf, uint32_t count);
int32_t pipe_write(struct pipe* p, const void* buf, uint32_t count);
void pipe_close(struct pipe* p, bool write_end);    // the last fd on that end went away

#endif
