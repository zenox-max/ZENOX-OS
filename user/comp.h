#pragma once
/*
 * ZenoxOS compositor protocol v2 (bounded multi-window).
 *
 * Control messages are fixed-size structures exchanged over a pipe pair; pixel
 * data lives in shared-memory objects owned by the clients. Every message
 * carries its type, the protocol version and its own size, and every field is
 * validated by the receiver.
 *
 * v2 adds window identifiers (generation tagged), MOVE/RAISE/LOWER/SHOW/HIDE,
 * ACK and EVENT. The message layout is v1-compatible: `event` reuses the
 * padding the v1 structure had, so every other field keeps its offset.
 */
#include "zxlib.h"

#define COMP_PROTO_VERSION 4u
#define COMP_MAX_DAMAGE    4u
#define COMP_MAX_DIM       2048u
#define COMP_BUFFERS       2u
#define COMP_MAX_WINDOWS   4u

/* Window id: (generation << 8) | slot. Slot 0 is reserved for the single
 * client mode, demo clients use slots 1..COMP_MAX_WINDOWS. */
#define COMP_WINDOW_ID(slot, gen) (((zx_u32)(gen) << 8) | (zx_u32)(slot))

enum {
    COMP_MSG_HELLO = 1,   /* client -> compositor: version */
    COMP_MSG_WELCOME = 2, /* compositor -> client: display w/h, pitch, format */
    COMP_MSG_CREATE = 3,  /* client -> compositor: shm handle + surface geometry */
    COMP_MSG_CREATED = 4, /* compositor -> client: window id + on-screen rect */
    COMP_MSG_COMMIT = 5,  /* client -> compositor: buffer + damage rectangles */
    COMP_MSG_RELEASE = 6, /* compositor -> client: buffer may be reused */
    COMP_MSG_DESTROY = 7,
    COMP_MSG_DESTROYED = 8,
    COMP_MSG_ERROR = 9,
    COMP_MSG_SHUTDOWN = 10,
    COMP_MSG_MOVE = 11,   /* client -> compositor: x, y */
    COMP_MSG_RAISE = 12,  /* client -> compositor: bring to front */
    COMP_MSG_LOWER = 13,  /* client -> compositor: send to back */
    COMP_MSG_SHOW = 14,
    COMP_MSG_HIDE = 15,
    COMP_MSG_ACK = 16,    /* client -> compositor: non-commit operation done */
    COMP_MSG_EVENT = 17,  /* compositor -> client: event code (test scenario) */
    COMP_MSG_INPUT = 18,  /* compositor -> client: routed input event */
    COMP_MSG_FOCUS_GAINED = 19,
    COMP_MSG_FOCUS_LOST = 20,
    COMP_MSG_SPAWN = 21,     /* desktop -> compositor: launch text[] */
    COMP_MSG_SET_TITLE = 22  /* client -> compositor: window title in text[] */
};

/* COMP_MSG_INPUT kinds (m.event). Fields: buffer = button mask or key code,
 * x/y = window-local pointer position, w/h = global pointer position,
 * damage[0][0..1] = dx/dy, error = tick timestamp. */
enum {
    COMP_INPUT_POINTER_MOVE = 1,
    COMP_INPUT_BUTTON_DOWN = 2,
    COMP_INPUT_BUTTON_UP = 3,
    COMP_INPUT_KEY_DOWN = 4,
    COMP_INPUT_KEY_UP = 5
};

enum {
    COMP_ERR_NONE = 0,
    COMP_ERR_VERSION = 1,
    COMP_ERR_STATE = 2,
    COMP_ERR_INVALID = 3,
    COMP_ERR_NOMEM = 4,
    COMP_ERR_BUSY = 5,
    COMP_ERR_DISPLAY = 6,
    COMP_ERR_LIMIT = 7
};

/* Scenario events used by the demo driver. */
enum {
    COMP_EV_CREATE = 1,
    COMP_EV_RAISE = 2,
    COMP_EV_LOWER = 3,
    COMP_EV_HIDE = 4,
    COMP_EV_SHOW_MOVE = 5,
    COMP_EV_DESTROY = 6,
    COMP_EV_CRASH = 7,
    COMP_EV_CLOSE = 8 /* compositor asks the client to exit */
};

typedef struct {
    zx_u32 type;
    zx_u32 version;
    zx_u32 size;
    zx_u32 window;     /* generation-tagged window id */
    zx_u32 buffer;
    zx_u32 event;      /* EVENT/INPUT code; 0 otherwise */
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
    char  text[64];    /* executable path (SPAWN), window title (SET_TITLE) */
} comp_msg_t;

_Static_assert(sizeof(comp_msg_t) == 200, "compositor message ABI");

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
