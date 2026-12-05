/* Pipes. One CPU: interrupts off makes a check and the block after it one
 * step, so a wake-up can't fall between them. Waiting threads queue on
 * their general_tag (thread_wait), and a signal can end their wait. */
#include <system.h>
#include <lib/list.h>
#include <lib/debug.h>
#include <fs/pipe.h>
#include <kernel/memory.h>
#include <kernel/thread.h>
#include <kernel/interrupt.h>

struct pipe {
    uint32_t head, tail;    // where the next byte goes, comes from
    uint32_t count;         // bytes in buf
    bool read_open, write_open;
    list readers, writers;  // threads waiting for data, for room
    char buf[];             // the rest of the page
};

#define PIPE_SIZE (PG_SIZE - sizeof(struct pipe))

struct pipe* pipe_create(void) {
    struct pipe* p = get_kernel_pages(1);   // zeroed
    if (p == NULL) {
        return NULL;
    }
    p->read_open = p->write_open = true;
    list_init(&p->readers);
    list_init(&p->writers);
    return p;
}

/* At least one byte, or 0 at the end (the write end is closed and the
 * pipe is empty); ERESTART if a signal comes first. */
int32_t pipe_read(struct pipe* p, void* buf, uint32_t count) {
    char* dst = buf;
    uint32_t n = 0;
    if (count == 0) {
        return 0;
    }
    INTR_STATUS old = close_intr();
    while (p->count == 0 && p->write_open) {
        if (!thread_wait(&p->readers, TASK_BLOCKED)) {
            set_intr_status(old);
            return ERESTART;
        }
    }
    while (n < count && p->count > 0) {
        dst[n++] = p->buf[p->tail];
        p->tail = (p->tail + 1) % PIPE_SIZE;
        p->count--;
    }
    if (n > 0) {
        thread_wake_all(&p->writers);
    }
    set_intr_status(old);
    return n;
}

/* All count bytes, waiting for room as needed. If the read end closes, the
 * writer gets SIGPIPE, and the write returns what went in before, or -1.
 * If a signal comes while it waits: what went in, or ERESTART if nothing
 * did. */
int32_t pipe_write(struct pipe* p, const void* buf, uint32_t count) {
    const char* src = buf;
    uint32_t n = 0;
    INTR_STATUS old = close_intr();
    while (n < count && p->read_open) {
        if (p->count == PIPE_SIZE) {
            thread_wake_all(&p->readers);
            if (!thread_wait(&p->writers, TASK_BLOCKED)) {
                set_intr_status(old);
                return n > 0 ? (int32_t)n : ERESTART;
            }
            continue;
        }
        p->buf[p->head] = src[n++];
        p->head = (p->head + 1) % PIPE_SIZE;
        p->count++;
    }
    if (n > 0) {
        thread_wake_all(&p->readers);
    }
    if (n < count) {    // nobody reads any more
        signal_send(running_thread(), SIGPIPE);
    }
    set_intr_status(old);
    return n > 0 || count == 0 ? (int32_t)n : -1;
}

void pipe_close(struct pipe* p, bool write_end) {
    INTR_STATUS old = close_intr();
    if (write_end) {
        p->write_open = false;
        thread_wake_all(&p->readers);   // they see the end
    } else {
        p->read_open = false;
        thread_wake_all(&p->writers);   // they give up
    }
    bool gone = !p->read_open && !p->write_open;
    set_intr_status(old);
    if (gone) {
        ASSERT(list_empty(&p->readers) && list_empty(&p->writers));
        free_kernel_pages(p, 1);
    }
}
