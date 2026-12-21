#pragma once
/*
 * ZenoxOS compositor protocol v1 (single surface).
 *
 * Control messages are fixed-size structures exchanged over a pipe pair;
 * pixel data lives in a shared-memory object owned by the client. Every
 * message carries its type, the protocol version and its own size, and every
 * field is validated by the receiver.
 */
#include "zxlib.h"

#define COMP_PROTO_VERSION 1u
#define COMP_MAX_DAMAGE    4u
#define COMP_MAX_DIM       2048u
#define COMP_BUFFERS       2u
#define COMP_SURFACE_ID    1u

enum {
    COMP_MSG_HELLO = 1,  /* client -> compositor: version */
    COMP_MSG_WELCOME = 2,/* compositor -> client: display width/height/pitch/format */
    COMP_MSG_CREATE = 3, /* client -> compositor: shm handle + surface geometry */
    COMP_MSG_CREATED = 4,/* compositor -> client: surface id + window rect */
    COMP_MSG_COMMIT = 5, /* client -> compositor: buffer + damage rectangles */
    COMP_MSG_RELEASE = 6,/* compositor -> client: buffer may be reused */
    COMP_MSG_DESTROY = 7,/* client -> compositor */
    COMP_MSG_DESTROYED = 8,
    COMP_MSG_ERROR = 9,  /* compositor -> client */
    COMP_MSG_SHUTDOWN = 10
};

enum {
    COMP_ERR_NONE = 0,
    COMP_ERR_VERSION = 1,
    COMP_ERR_STATE = 2,
    COMP_ERR_INVALID = 3,
    COMP_ERR_NOMEM = 4,
    COMP_ERR_BUSY = 5,
    COMP_ERR_DISPLAY = 6
};

typedef struct {
    zx_u32 type;
    zx_u32 version;
    zx_u32 size;
    zx_u32 surface;
    zx_u32 buffer;
    zx_u64 shm_handle;
    zx_i32 x;
    zx_i32 y;
    zx_i32 w;
    zx_i32 h;
    zx_u32 pitch;
    zx_u32 format;
    zx_u32 damage_count;
    zx_i32 damage[COMP_MAX_DAMAGE][4];
    zx_i64 error;
} comp_msg_t;

_Static_assert(sizeof(comp_msg_t) == 136, "compositor message ABI");

/* Returns 1 on success, 0 on EOF, -1 on error. */
static inline int comp_read_full(int fd, void *buf, zx_u64 len)
{
    unsigned char *p = (unsigned char *)buf;
    zx_u64 done = 0;
    while (done < len) {
        long n = zx_read(fd, p + done, len - done);
        if (n < 0) {
            return -1;
        }
        if (n == 0) {
            return 0;
        }
        done += (zx_u64)n;
    }
    return 1;
}

static inline int comp_write_full(int fd, const void *buf, zx_u64 len)
{
    const unsigned char *p = (const unsigned char *)buf;
    zx_u64 done = 0;
    while (done < len) {
        long n = zx_write(fd, p + done, len - done);
        if (n <= 0) {
            return -1;
        }
        done += (zx_u64)n;
    }
    return 1;
}

static inline void comp_msg_init(comp_msg_t *m, zx_u32 type)
{
    memset(m, 0, sizeof(*m));
    m->type = type;
    m->version = COMP_PROTO_VERSION;
    m->size = (zx_u32)sizeof(comp_msg_t);
}

static inline int comp_send(int fd, comp_msg_t *m)
{
    return comp_write_full(fd, m, sizeof(*m));
}

static inline int comp_recv(int fd, comp_msg_t *m)
{
    return comp_read_full(fd, m, sizeof(*m));
}
