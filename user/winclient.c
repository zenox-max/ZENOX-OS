/*
 * ZenoxOS compositor demo client.
 *
 * One window per process. The compositor passes the role parameters on the
 * command line and drives the client with EVENT messages; input and focus
 * messages update three small indicator squares in the surface:
 *
 *   (4,4)  pointer: 0x20 idle, 0xA0 moved, 0xC0 button held
 *   (24,4) key:     0x40 + (key downs % 4) * 0x20  (counter shade)
 *   (44,4) focus:   0x20 unfocused, 0xF0 focused
 *
 * Commits always carry bounded damage (the indicator strip or the full
 * surface on the first frame), never a full redraw of unchanged regions.
 *
 * argv: <index> <gray> <x> <y> <w> <h>
 */
#include "zxlib.h"
#include <stdbool.h>
#include <stdint.h>
#include "comp.h"

static int    g_wr;
static zx_u32 g_window;
static zx_u8 *g_base;
static zx_u64 g_pitch;
static zx_u32 g_w;
static zx_u32 g_h;
static zx_u8  g_gray;
static int    g_free[COMP_BUFFERS];
static bool   g_pending_create;

static zx_u8 g_sq_ptr = 0x20;
static zx_u8 g_sq_key = 0x40;
static zx_u8 g_sq_focus = 0x20;
static zx_u32 g_key_count;
static bool g_need_render;

static void send_msg(comp_msg_t *m)
{
    (void)comp_send(g_wr, m);
}

static void put_square(zx_u8 *buf, int x, int y, zx_u8 v)
{
    for (int row = 0; row < 16; row++) {
        zx_u8 *line = buf + (zx_u64)(y + row) * g_pitch + (zx_u64)x * 4u;
        for (int col = 0; col < 16; col++) {
            line[col * 4 + 0] = v;
            line[col * 4 + 1] = v;
            line[col * 4 + 2] = v;
            line[col * 4 + 3] = 0;
        }
    }
}

/* Redraws the whole surface into a free buffer and commits `dw x dh` damage. */
static void render_commit(int dx, int dy, int dw, int dh)
{
    int b = -1;
    for (int i = 0; i < (int)COMP_BUFFERS; i++) {
        if (g_free[i]) {
            b = i;
            break;
        }
    }
    if (b < 0) {
        g_need_render = true; /* both buffers held: repaint on the next release */
        return;
    }
    g_need_render = false;
    g_free[b] = 0;
    zx_u8 *buf = g_base + (zx_u64)b * g_pitch * g_h;
    for (zx_u32 row = 0; row < g_h; row++) {
        memset(buf + (zx_u64)row * g_pitch, g_gray, g_pitch);
    }
    put_square(buf, 4, 4, g_sq_ptr);
    put_square(buf, 24, 4, g_sq_key);
    put_square(buf, 44, 4, g_sq_focus);

    comp_msg_t m;
    comp_msg_init(&m, COMP_MSG_COMMIT);
    m.window = g_window;
    m.buffer = (zx_u32)b;
    m.damage_count = 1;
    m.damage[0][0] = dx;
    m.damage[0][1] = dy;
    m.damage[0][2] = dw;
    m.damage[0][3] = dh;
    send_msg(&m);
}

static void handle_event(const comp_msg_t *m)
{
    switch (m->event) {
    case COMP_EV_CREATE:
        if (g_window == 0) {
            g_pending_create = true;
        } else {
            render_commit(0, 0, (int)g_w, (int)g_h);
        }
        break;
    case COMP_EV_RAISE:
    case COMP_EV_LOWER:
    case COMP_EV_HIDE: {
        comp_msg_t r;
        comp_msg_init(&r, m->event == COMP_EV_RAISE ? COMP_MSG_RAISE :
                          m->event == COMP_EV_LOWER ? COMP_MSG_LOWER : COMP_MSG_HIDE);
        r.window = g_window;
        send_msg(&r);
        comp_msg_init(&r, COMP_MSG_ACK);
        r.window = g_window;
        send_msg(&r);
        break;
    }
    case COMP_EV_SHOW_MOVE: {
        comp_msg_t r;
        comp_msg_init(&r, COMP_MSG_SHOW);
        r.window = g_window;
        send_msg(&r);
        comp_msg_init(&r, COMP_MSG_MOVE);
        r.window = g_window;
        r.x = m->x;
        r.y = m->y;
        send_msg(&r);
        render_commit(0, 0, (int)g_w, (int)g_h);
        break;
    }
    case COMP_EV_DESTROY: {
        comp_msg_t r;
        comp_msg_init(&r, COMP_MSG_DESTROY);
        r.window = g_window;
        send_msg(&r);
        break;
    }
    case COMP_EV_CRASH:
        zx_exit(3);
        break;
    default:
        break;
    }
}

static void handle_input(const comp_msg_t *m)
{
    if (m->event == COMP_INPUT_POINTER_MOVE) {
        g_sq_ptr = 0xA0;
    } else if (m->event == COMP_INPUT_BUTTON_DOWN) {
        g_sq_ptr = 0xC0;
    } else if (m->event == COMP_INPUT_BUTTON_UP) {
        g_sq_ptr = 0xA0;
    } else if (m->event == COMP_INPUT_KEY_DOWN) {
        g_key_count++;
        g_sq_key = (zx_u8)(0x40 + (g_key_count % 4u) * 0x20u);
    }
    render_commit(4, 4, 60, 16);
}

int main(int argc, char **argv, char **envp)
{
    (void)envp;
    if (argc < 7) {
        return 1;
    }
    g_gray = (zx_u8)atoi(argv[2]);
    const int px = atoi(argv[3]);
    const int py = atoi(argv[4]);
    g_w = (zx_u32)atoi(argv[5]);
    g_h = (zx_u32)atoi(argv[6]);
    g_pitch = (zx_u64)g_w * 4u;
    g_free[0] = g_free[1] = 1;

    g_wr = 1; /* stdout is the compositor pipe */
    comp_msg_t m;
    comp_msg_init(&m, COMP_MSG_HELLO);
    (void)comp_send(g_wr, &m);
    if (comp_recv(0, &m) != 1 || m.type != COMP_MSG_WELCOME) {
        return 1;
    }
    const zx_u32 format = m.format;

    zx_shm_result_t shm;
    if (zx_shm(ZX_SHM_CREATE, g_pitch * g_h * COMP_BUFFERS, &shm) < 0) {
        return 1;
    }
    g_base = (zx_u8 *)shm.address;

    comp_msg_init(&m, COMP_MSG_CREATE);
    m.shm_handle = shm.handle;
    m.x = px;
    m.y = py;
    m.w = (zx_i32)g_w;
    m.h = (zx_i32)g_h;
    m.pitch = (zx_u32)g_pitch;
    m.format = format;
    send_msg(&m);

    for (;;) {
        if (comp_recv(0, &m) != 1) {
            break;
        }
        switch (m.type) {
        case COMP_MSG_CREATED:
            g_window = m.window;
            if (g_pending_create) {
                g_pending_create = false;
                render_commit(0, 0, (int)g_w, (int)g_h);
            }
            break;
        case COMP_MSG_RELEASE:
            g_free[m.buffer] = 1;
            if (g_need_render) {
                render_commit(4, 4, 60, 16);
            }
            break;
        case COMP_MSG_INPUT:
            handle_input(&m);
            break;
        case COMP_MSG_FOCUS_GAINED:
            g_sq_focus = 0xF0;
            render_commit(4, 4, 60, 16);
            break;
        case COMP_MSG_FOCUS_LOST:
            g_sq_focus = 0x20;
            render_commit(4, 4, 60, 16);
            break;
        case COMP_MSG_EVENT:
            handle_event(&m);
            break;
        case COMP_MSG_ERROR:
            return 1;
        case COMP_MSG_DESTROYED:
        case COMP_MSG_SHUTDOWN:
            return 0;
        default:
            break;
        }
    }
    return 0;
}
