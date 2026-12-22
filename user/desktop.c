/*
 * ZenoxOS desktop shell (ring 3).
 *
 * Owns one full-screen compositor surface placed at the back of the stack. It
 * draws the desktop background, a compact system panel and the application
 * launcher, and asks the compositor to spawn applications (the compositor owns
 * the window registry and decorations). It never touches the framebuffer.
 *
 * Palette: #050505 / #101010 / #181818 / #F2F2F2 / #888888 / #8B111B
 */
#include "zxlib.h"
#include <stdbool.h>
#include <stdint.h>
#include "comp.h"
#include "zxtext.h"

#define PANEL_H   34
#define APPS_X    120
#define APPS_W    80
#define EXIT_W    72
#define LAUNCH_X  12
#define LAUNCH_Y  (PANEL_H + 8)
#define LAUNCH_W  280

#define C_BLACK   0x050505u
#define C_SURF0   0x101010u
#define C_SURF1   0x181818u
#define C_WHITE   0xF2F2F2u
#define C_MUTED   0x888888u
#define C_RED     0x8B111Bu

static int g_wr;
static int g_rd;
static zx_u32 g_window;
static zx_u8 *g_base;
static zx_u64 g_pitch;
static zx_u32 g_w;
static zx_u32 g_h;
static zx_u32 g_format;
static zx_display_info_t g_disp;
static int g_free[COMP_BUFFERS];
static bool g_need_render;
static bool g_quit;
static bool g_launcher;
static char g_apps[4][16];
static int g_app_count;
static zx_u8 g_msg[sizeof(comp_msg_t)];
static zx_u32 g_msg_len;

static zx_u32 pk(zx_u32 rgb)
{
    return zx_color_pack(&g_disp, rgb);
}

static void fill(zx_u8 *buf, int x, int y, int w, int h, zx_u32 rgb)
{
    zx_surface_fill(buf, (zx_u32)g_pitch, g_w, g_h, x, y, w, h, pk(rgb));
}

static void text(zx_u8 *buf, int x, int y, zx_u32 fg, zx_u32 bg, const char *s)
{
    (void)zx_text_draw(buf, (zx_u32)g_pitch, x, y, pk(fg), pk(bg), s);
}

static void send_msg(comp_msg_t *m)
{
    if (comp_send(g_wr, m) != 1) {
        g_quit = true;
    }
}

static int recv_msg(comp_msg_t *m)
{
    return comp_recv(g_rd, m);
}

static void render_commit(void)
{
    int b = -1;
    for (int i = 0; i < (int)COMP_BUFFERS; i++) {
        if (g_free[i]) {
            b = i;
            break;
        }
    }
    if (b < 0) {
        g_need_render = true; /* repaint when a buffer is released */
        return;
    }
    g_need_render = false;
    g_free[b] = 0;
    zx_u8 *buf = g_base + (zx_u64)b * g_pitch * g_h;

    /* Background: deep black with a technical grid and one red edge. */
    fill(buf, 0, 0, (int)g_w, (int)g_h, C_BLACK);
    for (int x = 0; x < (int)g_w; x += 64) {
        fill(buf, x, PANEL_H, 1, (int)g_h - PANEL_H, C_SURF0);
    }
    for (int y = PANEL_H; y < (int)g_h; y += 64) {
        fill(buf, 0, y, (int)g_w, 1, C_SURF0);
    }
    fill(buf, 0, PANEL_H, 4, (int)g_h - PANEL_H, C_RED);

    /* Panel. */
    fill(buf, 0, 0, (int)g_w, PANEL_H, C_SURF0);
    fill(buf, 0, PANEL_H - 1, (int)g_w, 1, C_SURF1);
    text(buf, 16, 9, C_WHITE, C_SURF0, "ZENOX OS");
    fill(buf, APPS_X, 6, APPS_W, PANEL_H - 12, g_launcher ? C_RED : C_SURF1);
    text(buf, APPS_X + 16, 9, C_WHITE, g_launcher ? C_RED : C_SURF1, "APPS");
    fill(buf, (int)g_w - (EXIT_W + 18), 6, EXIT_W, PANEL_H - 12, C_SURF1);
    text(buf, (int)g_w - (EXIT_W + 10), 9, C_MUTED, C_SURF1, "EXIT");

    char up[24];
    const zx_u64 ticks = (zx_u64)zx_info(ZX_INFO_UPTIME_TICKS);
    const zx_u64 hz = (zx_u64)zx_info(ZX_INFO_TICK_HZ);
    const zx_u64 secs = hz ? ticks / hz : 0;
    snprintf(up, sizeof(up), "UP %02u:%02u:%02u", (unsigned)(secs / 3600u),
             (unsigned)((secs / 60u) % 60u), (unsigned)(secs % 60u));
    text(buf, (int)g_w - (EXIT_W + 18) - 12 * 8 - 12, 9, C_MUTED, C_SURF0, up);

    /* Launcher. */
    if (g_launcher) {
        const int lh = 40 + g_app_count * 28 + 8;
        fill(buf, LAUNCH_X, LAUNCH_Y, LAUNCH_W, lh, C_SURF0);
        fill(buf, LAUNCH_X, LAUNCH_Y, 2, lh, C_RED);
        text(buf, LAUNCH_X + 12, LAUNCH_Y + 8, C_MUTED, C_SURF0, "APPLICATIONS");
        for (int i = 0; i < g_app_count; i++) {
            const int ry = LAUNCH_Y + 32 + i * 28;
            fill(buf, LAUNCH_X + 8, ry, LAUNCH_W - 16, 24, C_SURF1);
            text(buf, LAUNCH_X + 16, ry + 4, C_WHITE, C_SURF1, g_apps[i]);
        }
    }

    comp_msg_t m;
    comp_msg_init(&m, COMP_MSG_COMMIT);
    m.window = g_window;
    m.buffer = (zx_u32)b;
    m.damage_count = g_launcher ? 2u : 1u;
    m.damage[0][0] = 0;
    m.damage[0][1] = 0;
    m.damage[0][2] = (zx_i32)g_w;
    m.damage[0][3] = PANEL_H;
    if (g_launcher) {
        m.damage[1][0] = LAUNCH_X;
        m.damage[1][1] = LAUNCH_Y;
        m.damage[1][2] = LAUNCH_W;
        m.damage[1][3] = 40 + g_app_count * 28 + 8;
    }
    send_msg(&m);
}

static void discover_apps(void)
{
    static const char *const candidates[] = { "/WINCLIENT.ELF" };
    g_app_count = 0;
    for (zx_u32 i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        zx_stat_t st;
        if (zx_stat(candidates[i], &st) == 0 && g_app_count < 4) {
            strncpy(g_apps[g_app_count], candidates[i] + 1, 15); /* basename only */
            g_apps[g_app_count][15] = 0;
            g_app_count++;
        }
    }
}

static void on_click(int x, int y)
{
    printf("desktop: click %d,%d\n", x, y);
    if (x >= APPS_X && x < APPS_X + APPS_W && y >= 6 && y < PANEL_H - 6) {
        g_launcher = !g_launcher;
        render_commit();
        return;
    }
    if (x >= (int)g_w - (EXIT_W + 18) && x < (int)g_w - 18 && y >= 6 && y < PANEL_H - 6) {
        g_quit = true;
        return;
    }
    if (g_launcher) {
        for (int i = 0; i < g_app_count; i++) {
            const int ry = LAUNCH_Y + 32 + i * 28;
            if (x >= LAUNCH_X + 8 && x < LAUNCH_X + LAUNCH_W - 8 && y >= ry && y < ry + 24) {
                comp_msg_t m;
                comp_msg_init(&m, COMP_MSG_SPAWN);
                strncpy(m.text, g_apps[i], sizeof(m.text) - 1);
                /* the spawned executable is resolved from the root */
                m.text[0] = '/';
                send_msg(&m);
                g_launcher = false;
                render_commit();
                return;
            }
        }
        g_launcher = false;
        render_commit();
    }
}

static void handle_msg(const comp_msg_t *m)
{
    switch (m->type) {
    case COMP_MSG_RELEASE:
        if (m->buffer < COMP_BUFFERS) {
            g_free[m->buffer] = 1;
        }
        if (g_need_render) {
            render_commit();
        }
        break;
    case COMP_MSG_INPUT:
        if (m->event == COMP_INPUT_BUTTON_DOWN) {
            on_click(m->x, m->y);
        } else if (m->event == COMP_INPUT_KEY_DOWN && m->buffer == 'q') {
            g_quit = true; /* keyboard quit path (also used by the test harness) */
        }
        break;
    case COMP_MSG_EVENT:
        if (m->event == COMP_EV_CLOSE) {
            g_quit = true;
        }
        break;
    case COMP_MSG_ERROR:
        break;
    default:
        break;
    }
}

int main(int argc, char **argv, char **envp)
{
    (void)argc;
    (void)argv;
    int to_comp[2];
    int from_comp[2];
    if (zx_pipe(to_comp) != 0 || zx_pipe(from_comp) != 0) {
        printf("desktop: pipe creation failed\n");
        return 1;
    }
    char *cargv[] = { "/COMPOSITOR.ELF", "--desktop", 0 };
    const long cpid = zx_spawn_stdio("/COMPOSITOR.ELF", cargv, envp, to_comp[0], from_comp[1]);
    (void)zx_close(to_comp[0]);
    (void)zx_close(from_comp[1]);
    if (cpid < 0) {
        printf("desktop: compositor spawn failed (%ld)\n", cpid);
        return 1;
    }
    g_wr = to_comp[1];
    g_rd = from_comp[0];

    comp_msg_t m;
    comp_msg_init(&m, COMP_MSG_HELLO);
    send_msg(&m);
    if (recv_msg(&m) != 1 || m.type != COMP_MSG_WELCOME) {
        printf("desktop: compositor handshake failed\n");
        return 1;
    }
    g_w = (zx_u32)m.x;
    g_h = (zx_u32)m.y;
    g_format = m.format;
    g_pitch = (zx_u64)g_w * 4u;
    if (zx_display(ZX_DISPLAY_INFO, &g_disp) < 0) {
        printf("desktop: display info failed\n");
        return 1;
    }

    zx_shm_result_t shm;
    if (zx_shm(ZX_SHM_CREATE, g_pitch * g_h * COMP_BUFFERS, &shm) < 0) {
        printf("desktop: surface allocation failed\n");
        return 1;
    }
    g_base = (zx_u8 *)shm.address;
    g_free[0] = g_free[1] = 1;

    comp_msg_init(&m, COMP_MSG_CREATE);
    m.shm_handle = shm.handle;
    m.x = 0;
    m.y = 0;
    m.w = (zx_i32)g_w;
    m.h = (zx_i32)g_h;
    m.pitch = (zx_u32)g_pitch;
    m.format = g_format;
    strncpy(m.text, "ZENOX OS", sizeof(m.text) - 1);
    send_msg(&m);
    if (recv_msg(&m) != 1 || m.type != COMP_MSG_CREATED) {
        printf("desktop: surface registration failed\n");
        return 1;
    }
    g_window = m.window;
    printf("desktop: session started %ux%u at %d,%d\n", (unsigned)g_w, (unsigned)g_h,
           (int)m.x, (int)m.y);

    discover_apps();
    render_commit();

    while (!g_quit) {
        /* Drain compositor messages without blocking. */
        for (;;) {
            const zx_u32 want = (zx_u32)sizeof(comp_msg_t) - g_msg_len;
            const long r = zx_read_flags(g_rd, g_msg + g_msg_len, want, ZX_READ_NONBLOCK);
            if (r == -ZX_EAGAIN) {
                break;
            }
            if (r <= 0) {
                g_quit = true; /* compositor gone */
                break;
            }
            g_msg_len += (zx_u32)r;
            if (g_msg_len == sizeof(comp_msg_t)) {
                comp_msg_t msg;
                memcpy(&msg, g_msg, sizeof(msg));
                g_msg_len = 0;
                handle_msg(&msg);
            }
        }
        if (g_quit) {
            break;
        }
        zx_input_event_t evs[8];
        const long n = zx_input_read(evs, 8);
        if (n < 0) {
            break;
        }
        zx_sleep(1);
    }

    comp_msg_init(&m, COMP_MSG_SHUTDOWN);
    send_msg(&m);
    (void)zx_close(g_wr);
    (void)zx_close(g_rd);
    zx_u64 status = 0;
    (void)zx_wait(cpid, &status);
    printf("desktop: session ended\n");
    return 0;
}
