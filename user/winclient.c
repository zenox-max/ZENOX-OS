/*
 * ZenoxOS compositor demo client.
 *
 * One window per process. The compositor passes the role parameters on the
 * command line and drives the client with EVENT messages; every action is
 * acknowledged with a COMMIT or an ACK so the compositor's scenario stays
 * deterministic.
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

static void send_msg(comp_msg_t *m)
{
    (void)comp_send(g_wr, m);
}

static int take_buffer(void)
{
    for (;;) {
        for (int i = 0; i < (int)COMP_BUFFERS; i++) {
            if (g_free[i]) {
                g_free[i] = 0;
                return i;
            }
        }
        comp_msg_t m;
        if (comp_recv(0, &m) != 1 || m.type == COMP_MSG_ERROR) {
            zx_exit(1);
        }
        if (m.type == COMP_MSG_RELEASE) {
            g_free[m.buffer] = 1;
        }
    }
}

static void draw_commit(int x, int y, int w, int h)
{
    const int b = take_buffer();
    zx_u8 *buf = g_base + (zx_u64)b * g_pitch * g_h;
    for (zx_u32 row = 0; row < g_h; row++) {
        memset(buf + (zx_u64)row * g_pitch, g_gray, g_pitch);
    }
    comp_msg_t m;
    comp_msg_init(&m, COMP_MSG_COMMIT);
    m.window = g_window;
    m.buffer = (zx_u32)b;
    m.damage_count = 1;
    m.damage[0][0] = x;
    m.damage[0][1] = y;
    m.damage[0][2] = w;
    m.damage[0][3] = h;
    send_msg(&m);
}

static void simple_op(zx_u32 type)
{
    comp_msg_t m;
    comp_msg_init(&m, type);
    m.window = g_window;
    send_msg(&m);
    comp_msg_init(&m, COMP_MSG_ACK);
    m.window = g_window;
    send_msg(&m);
}

static void handle_event(const comp_msg_t *m)
{
    switch (m->event) {
    case COMP_EV_CREATE:
        if (g_window == 0) {
            g_pending_create = true;
        } else {
            draw_commit(0, 0, (int)g_w, (int)g_h);
        }
        break;
    case COMP_EV_RAISE:
        simple_op(COMP_MSG_RAISE);
        break;
    case COMP_EV_LOWER:
        simple_op(COMP_MSG_LOWER);
        break;
    case COMP_EV_HIDE:
        simple_op(COMP_MSG_HIDE);
        break;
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
        draw_commit(0, 0, (int)g_w, (int)g_h);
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
                draw_commit(0, 0, (int)g_w, (int)g_h);
            }
            break;
        case COMP_MSG_RELEASE:
            g_free[m.buffer] = 1;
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
