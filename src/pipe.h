#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Anonymous pipes: a bounded kernel buffer with independent read and write
 * endpoints. Each endpoint is reference counted by the descriptors that refer
 * to it (a descriptor owns exactly one reference, duplication adds one).
 * The pipe object is freed when both endpoint counts reach zero.
 */
/* 16 pipes: two per compositor client (request/reply), leaving room for
 * shell pipelines at the same time. Static cost: 16 x 4 KiB. */
#define PIPE_MAX         16
#define PIPE_BUFFER_SIZE 4096

#define PIPE_OK     0
#define PIPE_EPIPE (-1) /* no reader left */
#define PIPE_EIO   (-2)
#define PIPE_EAGAIN (-3) /* non-blocking read on an empty pipe */

typedef struct pipe pipe_t;

void    pipe_init(void);
pipe_t *pipe_create(void);          /* both endpoint counts start at 0 */

void    pipe_ref_read(pipe_t *p);
void    pipe_ref_write(pipe_t *p);
void    pipe_close_read(pipe_t *p);
void    pipe_close_write(pipe_t *p);

/* Copies up to len bytes. Blocks while empty (read) or full (write) using the
 * scheduler wait queues; no busy waiting. A read returns with *done == 0 at
 * EOF (all writers closed). A write with no readers returns PIPE_EPIPE. */
int     pipe_read(pipe_t *p, void *buf, size_t len, uint64_t *done, bool nonblock);
int     pipe_write(pipe_t *p, const void *buf, size_t len, uint64_t *done);

/* Releases a pipe that has no descriptor references (failure paths). */
void     pipe_abandon(pipe_t *p);

uint32_t pipe_read_refs(pipe_t *p);
uint32_t pipe_write_refs(pipe_t *p);

#ifdef __cplusplus
}
#endif
