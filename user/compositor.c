/*
 * ZenoxOS first user-space compositor (single surface).
 *
 * Runs entirely in ring 3: it owns the display capability, receives fixed
 * control messages over stdin/stdout pipes, reads the client's shared-memory
 * surface, validates damage rectangles and forwards bounded presentation
 * requests through SYS_DISPLAY. No framebuffer access happens here.
 */
#include "zxlib.h"
#include <stdbool.h>
#include "comp.h"

#define COMP_SURFACE_MAX_BYTES (8u * 1024u * 1024u)

typedef struct {
    int    active;
    zx_u64 shm_id;
    zx_u64 base;
    zx_u64 size;
    zx_u32 w;
    zx_u32 h;
    zx_u32 pitch;
    zx_u32 format;
    zx_i32 win_x;
    zx_i32 win_y;
    int    held[COMP_BUFFERS];
} surface_t;

static surface_t g_surf;
static zx_display_info_t g_display;
static int g_out_fd = 1;

/* Diagnostics only: stdout is the protocol channel. */
static void diag(const char *s)
{
    (void)zx_write(2, s, strlen(s));
}

static void send_msg(comp_msg_t *m)
{
    (void)comp_send(g_out_fd, m);
}

static void send_error(zx_i64 err)
{
    comp_msg_t m;
    comp_msg_init(&m, COMP_MSG_ERROR);
    m.error = err;
    send_msg(&m);
}

static int acquire_display(void)
{
    for (int i = 0; i < 100; i++) {
        const long rc = zx_display(ZX_DISPLAY_ACQUIRE, &g_display);
        if (rc == 0) {
            return 0;
        }
        if (rc != -ZX_EBUSY) {
            return (int)rc;
        }
        zx_sleep(1); /* a previous owner may still be shutting down */
    }
    return -ZX_EBUSY;
}

static bool surface_rect_valid(const zx_i32 r[4])
{
    return r[0] >= 0 && r[1] >= 0 && r[2] > 0 && r[3] > 0 &&
           (zx_u32)r[0] + (zx_u32)r[2] <= g_surf.w &&
           (zx_u32)r[1] + (zx_u32)r[3] <= g_surf.h;
}

static int handle_create(const comp_msg_t *m)
{
    if (g_surf.active) {
        return COMP_ERR_BUSY;
    }
    if (m->w <= 0 || m->h <= 0 || (zx_u32)m->w > COMP_MAX_DIM || (zx_u32)m->h > COMP_MAX_DIM) {
        return COMP_ERR_INVALID;
    }
    if (m->pitch < (zx_u32)m->w * 4u || m->format != g_display.format ||
        m->shm_handle == 0) {
        return COMP_ERR_INVALID;
    }
    zx_shm_result_t sr;
    if (zx_shm(ZX_SHM_MAP, m->shm_handle, &sr) < 0) {
        return COMP_ERR_INVALID;
    }
    const zx_u64 need = (zx_u64)m->pitch * (zx_u64)m->h * COMP_BUFFERS;
    if (need > COMP_SURFACE_MAX_BYTES || sr.size < need) {
        (void)zx_shm(ZX_SHM_UNMAP, m->shm_handle, 0);
        return COMP_ERR_NOMEM;
    }
    memset(&g_surf, 0, sizeof(g_surf));
    g_surf.active = 1;
    g_surf.shm_id = m->shm_handle;
    g_surf.base = sr.address;
    g_surf.size = sr.size;
    g_surf.w = (zx_u32)m->w;
    g_surf.h = (zx_u32)m->h;
    g_surf.pitch = m->pitch;
    g_surf.format = m->format;
    g_surf.win_x = (zx_i32)g_display.width - (zx_i32)m->w - 24;
    g_surf.win_y = (zx_i32)g_display.height - (zx_i32)m->h - 64;
    if (g_surf.win_x < 0) {
        g_surf.win_x = 0;
    }
    if (g_surf.win_y < 0) {
        g_surf.win_y = 0;
    }
    comp_msg_t r;
    comp_msg_init(&r, COMP_MSG_CREATED);
    r.surface = COMP_SURFACE_ID;
    r.x = g_surf.win_x;
    r.y = g_surf.win_y;
    r.w = (zx_i32)g_surf.w;
    r.h = (zx_i32)g_surf.h;
    send_msg(&r);
    return COMP_ERR_NONE;
}

static int handle_commit(const comp_msg_t *m)
{
    if (!g_surf.active) {
        return COMP_ERR_STATE;
    }
    if (m->buffer >= COMP_BUFFERS || g_surf.held[m->buffer] ||
        m->damage_count == 0 || m->damage_count > COMP_MAX_DAMAGE) {
        return COMP_ERR_INVALID;
    }

    /* Validate, merge (bounding boxes) and bound the damage list. */
    zx_i32 rects[COMP_MAX_DAMAGE][4];
    zx_u32 count = 0;
    for (zx_u32 i = 0; i < m->damage_count; i++) {
        const zx_i32 *r = m->damage[i];
        if (!surface_rect_valid(r)) {
            return COMP_ERR_INVALID;
        }
        bool merged = false;
        for (zx_u32 k = 0; k < count; k++) {
            const bool touch = r[0] <= rects[k][0] + rects[k][2] && rects[k][0] <= r[0] + r[2] &&
                               r[1] <= rects[k][1] + rects[k][3] && rects[k][1] <= r[1] + r[3];
            if (touch) {
                const zx_i32 x0 = rects[k][0] < r[0] ? rects[k][0] : r[0];
                const zx_i32 y0 = rects[k][1] < r[1] ? rects[k][1] : r[1];
                const zx_i32 x1 = rects[k][0] + rects[k][2] > r[0] + r[2] ? rects[k][0] + rects[k][2] : r[0] + r[2];
                const zx_i32 y1 = rects[k][1] + rects[k][3] > r[1] + r[3] ? rects[k][1] + rects[k][3] : r[1] + r[3];
                rects[k][0] = x0;
                rects[k][1] = y0;
                rects[k][2] = x1 - x0;
                rects[k][3] = y1 - y0;
                merged = true;
                break;
            }
        }
        if (!merged) {
            if (count < COMP_MAX_DAMAGE) {
                rects[count][0] = r[0];
                rects[count][1] = r[1];
                rects[count][2] = r[2];
                rects[count][3] = r[3];
                count++;
            } else {
                /* Capacity exceeded: one full-surface rectangle. */
                rects[0][0] = 0;
                rects[0][1] = 0;
                rects[0][2] = (zx_i32)g_surf.w;
                rects[0][3] = (zx_i32)g_surf.h;
                count = 1;
                break;
            }
        }
    }

    g_surf.held[m->buffer] = 1;
    const zx_u64 buf_off = (zx_u64)m->buffer * g_surf.pitch * g_surf.h;
    for (zx_u32 i = 0; i < count; i++) {
        zx_display_blit_t blit;
        blit.address = g_surf.base + buf_off + (zx_u64)rects[i][1] * g_surf.pitch +
                       (zx_u64)rects[i][0] * 4u;
        blit.x = g_surf.win_x + rects[i][0];
        blit.y = g_surf.win_y + rects[i][1];
        blit.w = rects[i][2];
        blit.h = rects[i][3];
        blit.pitch = g_surf.pitch;
        blit.format = g_surf.format;
        if (zx_display_present(&blit) < 0) {
            g_surf.held[m->buffer] = 0;
            return COMP_ERR_INVALID;
        }
    }
    g_surf.held[m->buffer] = 0;

    comp_msg_t r;
    comp_msg_init(&r, COMP_MSG_RELEASE);
    r.surface = COMP_SURFACE_ID;
    r.buffer = m->buffer;
    send_msg(&r);
    return COMP_ERR_NONE;
}

static int handle_destroy(void)
{
    if (!g_surf.active) {
        return COMP_ERR_STATE;
    }
    (void)zx_shm(ZX_SHM_UNMAP, g_surf.shm_id, 0);
    memset(&g_surf, 0, sizeof(g_surf));
    comp_msg_t r;
    comp_msg_init(&r, COMP_MSG_DESTROYED);
    send_msg(&r);
    return COMP_ERR_NONE;
}

int main(int argc, char **argv, char **envp)
{
    (void)argc;
    (void)argv;
    (void)envp;
    memset(&g_surf, 0, sizeof(g_surf));

    const int dacq = acquire_display();
    if (dacq != 0) {
        diag("compositor: display acquisition failed\n");
        return 1;
    }
    diag("compositor: display acquired\n");

    comp_msg_t m;
    if (comp_recv(0, &m) != 1) {
        (void)zx_display(ZX_DISPLAY_RELEASE, 0);
        return 0;
    }
    if (m.type != COMP_MSG_HELLO || m.version != COMP_PROTO_VERSION ||
        m.size != sizeof(comp_msg_t)) {
        send_error(m.version != COMP_PROTO_VERSION ? COMP_ERR_VERSION : COMP_ERR_INVALID);
        (void)zx_display(ZX_DISPLAY_RELEASE, 0);
        return 0;
    }
    comp_msg_t w;
    comp_msg_init(&w, COMP_MSG_WELCOME);
    w.x = (zx_i32)g_display.width;
    w.y = (zx_i32)g_display.height;
    w.w = (zx_i32)g_display.pitch;
    w.format = g_display.format;
    send_msg(&w);

    for (;;) {
        const int rr = comp_recv(0, &m);
        if (rr != 1) {
            break; /* client closed the pipe or exited */
        }
        if (m.size != sizeof(comp_msg_t) || m.version != COMP_PROTO_VERSION) {
            send_error(COMP_ERR_INVALID);
            continue;
        }
        int err = COMP_ERR_NONE;
        switch (m.type) {
        case COMP_MSG_CREATE:
            err = handle_create(&m);
            break;
        case COMP_MSG_COMMIT:
            err = handle_commit(&m);
            break;
        case COMP_MSG_DESTROY:
            err = handle_destroy();
            break;
        case COMP_MSG_SHUTDOWN:
            err = -1; /* leave the loop */
            break;
        default:
            err = COMP_ERR_INVALID;
            break;
        }
        if (err == -1) {
            break;
        }
        if (err != COMP_ERR_NONE) {
            send_error(err);
        }
    }

    if (g_surf.active) {
        (void)zx_shm(ZX_SHM_UNMAP, g_surf.shm_id, 0);
        memset(&g_surf, 0, sizeof(g_surf));
    }
    (void)zx_display(ZX_DISPLAY_RELEASE, 0);
    diag("compositor: display released, exiting\n");
    return 0;
}
