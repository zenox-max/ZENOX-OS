#include "pipe.h"
#include "io.h"
#include "thread.h"
#include "string.h"

struct pipe {
    bool     used;
    uint32_t read_refs;
    uint32_t write_refs;
    uint32_t read_pos;
    uint32_t write_pos;
    uint32_t count;
    uint8_t  buffer[PIPE_BUFFER_SIZE];
    wait_queue_t readers;
    wait_queue_t writers;
};

static struct pipe g_pipes[PIPE_MAX];

void pipe_init(void)
{
    memset(g_pipes, 0, sizeof(g_pipes));
}

pipe_t *pipe_create(void)
{
    const uint64_t flags = irq_save();
    pipe_t *p = NULL;
    for (uint32_t i = 0; i < PIPE_MAX; i++) {
        if (!g_pipes[i].used) {
            p = &g_pipes[i];
            break;
        }
    }
    if (p != NULL) {
        memset(p, 0, sizeof(*p));
        p->used = true;
        wait_queue_init(&p->readers);
        wait_queue_init(&p->writers);
    }
    irq_restore(flags);
    return p;
}

void pipe_ref_read(pipe_t *p)
{
    if (p == NULL) {
        return;
    }
    const uint64_t flags = irq_save();
    p->read_refs++;
    irq_restore(flags);
}

void pipe_ref_write(pipe_t *p)
{
    if (p == NULL) {
        return;
    }
    const uint64_t flags = irq_save();
    p->write_refs++;
    irq_restore(flags);
}

void pipe_close_read(pipe_t *p)
{
    if (p == NULL) {
        return;
    }
    const uint64_t flags = irq_save();
    if (p->read_refs > 0) {
        p->read_refs--;
    }
    if (p->read_refs == 0) {
        wait_queue_wake_all(&p->writers); /* writers see EPIPE */
    }
    if (p->read_refs == 0 && p->write_refs == 0) {
        p->used = false;
    }
    irq_restore(flags);
}

void pipe_close_write(pipe_t *p)
{
    if (p == NULL) {
        return;
    }
    const uint64_t flags = irq_save();
    if (p->write_refs > 0) {
        p->write_refs--;
    }
    if (p->write_refs == 0) {
        wait_queue_wake_all(&p->readers); /* readers see EOF */
    }
    if (p->read_refs == 0 && p->write_refs == 0) {
        p->used = false;
    }
    irq_restore(flags);
}

void pipe_abandon(pipe_t *p)
{
    if (p == NULL) {
        return;
    }
    const uint64_t flags = irq_save();
    if (p->read_refs == 0 && p->write_refs == 0) {
        p->used = false;
    }
    irq_restore(flags);
}

uint32_t pipe_read_refs(pipe_t *p)
{
    return p ? p->read_refs : 0;
}

uint32_t pipe_write_refs(pipe_t *p)
{
    return p ? p->write_refs : 0;
}

int pipe_read(pipe_t *p, void *buf, size_t len, uint64_t *done, bool nonblock)
{
    *done = 0;
    if (p == NULL || buf == NULL) {
        return PIPE_EIO;
    }
    if (len == 0) {
        return PIPE_OK;
    }
    uint8_t *out = (uint8_t *)buf;
    const uint64_t flags = irq_save();
    if (nonblock && p->count == 0 && p->write_refs != 0) {
        irq_restore(flags);
        return PIPE_EAGAIN; /* would block */
    }
    while (p->count == 0) {
        if (p->write_refs == 0) {
            irq_restore(flags);
            return PIPE_OK; /* EOF */
        }
        /* Atomic test-and-block: the condition was checked with interrupts
         * off and the wakeup cannot be lost. */
        wait_queue_wait(&p->readers);
    }
    size_t n = 0;
    while (n < len && p->count > 0) {
        out[n++] = p->buffer[p->read_pos];
        p->read_pos = (p->read_pos + 1u) % PIPE_BUFFER_SIZE;
        p->count--;
    }
    *done = n;
    wait_queue_wake_all(&p->writers);
    irq_restore(flags);
    return PIPE_OK;
}

int pipe_write(pipe_t *p, const void *buf, size_t len, uint64_t *done)
{
    *done = 0;
    if (p == NULL || buf == NULL) {
        return PIPE_EIO;
    }
    const uint8_t *in = (const uint8_t *)buf;
    const uint64_t flags = irq_save();
    uint64_t written = 0;
    while (written < len) {
        if (p->read_refs == 0) {
            irq_restore(flags);
            return written > 0 ? PIPE_OK : PIPE_EPIPE;
        }
        if (p->count == PIPE_BUFFER_SIZE) {
            wait_queue_wait(&p->writers);
            continue;
        }
        while (written < len && p->count < PIPE_BUFFER_SIZE) {
            p->buffer[p->write_pos] = in[written++];
            p->write_pos = (p->write_pos + 1u) % PIPE_BUFFER_SIZE;
            p->count++;
        }
        wait_queue_wake_all(&p->readers);
    }
    *done = written;
    irq_restore(flags);
    return PIPE_OK;
}
