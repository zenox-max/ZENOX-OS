/*
 * ZenoxOS multi-window compositor.
 *
 * Ring-3 process that owns the display capability, maintains a bounded window
 * registry (COMP_MAX_WINDOWS), composes opaque surfaces into a shared-memory
 * composition buffer and presents only damaged regions through SYS_DISPLAY.
 *
 * Modes:
 *   COMPOSITOR.ELF
 *       Single-client mode: one client on stdin/stdout (M7.3.2 arrangement).
 *   COMPOSITOR.ELF --demo CLIENT.ELF [CLIENT.ELF ...]
 *       Spawns the clients (one pipe pair each) and runs a scripted
 *       multi-window scenario. Each phase prints a marker and waits for one
 *       console line, so a harness can verify pixels deterministically.
 */
#include "zxlib.h"
#include <stdbool.h>
#include <stdint.h>
#include "comp.h"

#define COMP_DAMAGE_MAX 8
#define DEMO_MAX_CLIENTS (COMP_MAX_WINDOWS + 2)

typedef struct {
    int x, y, w, h;
} rect_t;

typedef struct {
    bool   used;
    zx_u32 id;
    int    slot;
    int    client;
    zx_i32 x, y;
    zx_u32 w, h;
    zx_u32 pitch;
    zx_u32 format;
    zx_u64 shm_id;
    zx_u64 base;
    zx_u64 size;
    int    front;
    bool   visible;
} window_t;

typedef struct {
    bool used;
    int  rd;
    int  wr;
    int  pid;
} client_t;

static window_t g_windows[COMP_MAX_WINDOWS];
static zx_u32   g_order[COMP_MAX_WINDOWS]; /* slots, front (top) first */
static zx_u32   g_order_count;
static zx_u32   g_generation[COMP_MAX_WINDOWS];
static client_t g_clients[DEMO_MAX_CLIENTS + 1];

static zx_display_info_t g_display;
static zx_u32 g_screen_pitch;
static zx_u8 *g_comp;
static zx_u64 g_comp_shm;

static rect_t g_damage[COMP_DAMAGE_MAX];
static zx_u32 g_damage_count;
static bool   g_damage_full;

/* ---------------------------------------------------------------- */
/* Diagnostics (stdout may be a protocol channel)                   */
/* ---------------------------------------------------------------- */
static void diag(const char *s)
{
    (void)zx_write(2, s, strlen(s));
}

static void diag_num(long v)
{
    char buf[24];
    itoa(v, buf, 10);
    diag(buf);
}

/* ---------------------------------------------------------------- */
/* Registry                                                         */
/* ---------------------------------------------------------------- */
static window_t *window_of_client(int client)
{
    for (int i = 0; i < (int)COMP_MAX_WINDOWS; i++) {
        if (g_windows[i].used && g_windows[i].client == client) {
            return &g_windows[i];
        }
    }
    return NULL;
}

static int registry_count(void)
{
    int n = 0;
    for (int i = 0; i < (int)COMP_MAX_WINDOWS; i++) {
        if (g_windows[i].used) {
            n++;
        }
    }
    return n;
}

static window_t *registry_alloc(int client)
{
    for (int i = 0; i < (int)COMP_MAX_WINDOWS; i++) {
        window_t *w = &g_windows[i];
        if (w->used) {
            continue;
        }
        memset(w, 0, sizeof(*w));
        w->used = true;
        w->slot = i;
        w->client = client;
        w->front = -1;
        w->visible = true;
        g_generation[i]++;
        if (g_generation[i] == 0) {
            g_generation[i] = 1;
        }
        w->id = COMP_WINDOW_ID(i, g_generation[i]);
        return w;
    }
    return NULL;
}

static void order_remove(int slot)
{
    zx_u32 n = 0;
    for (zx_u32 i = 0; i < g_order_count; i++) {
        if (g_order[i] != (zx_u32)slot) {
            g_order[n++] = g_order[i];
        }
    }
    g_order_count = n;
}

static void order_add_front(int slot)
{
    order_remove(slot);
    for (zx_u32 i = g_order_count; i > 0; i--) {
        g_order[i] = g_order[i - 1];
    }
    g_order[0] = (zx_u32)slot;
    g_order_count++;
}

static void order_add_back(int slot)
{
    order_remove(slot);
    g_order[g_order_count++] = (zx_u32)slot;
}

/* ---------------------------------------------------------------- */
/* Damage and composition                                           */
/* ---------------------------------------------------------------- */
static void damage_add(int x, int y, int w, int h)
{
    if (g_damage_full) {
        return;
    }
    int64_t xa = x;
    int64_t ya = y;
    int64_t wa = w;
    int64_t ha = h;
    if (wa <= 0 || ha <= 0) {
        return;
    }
    if (xa < 0) { wa += xa; xa = 0; }
    if (ya < 0) { ha += ya; ya = 0; }
    if (xa >= (int64_t)g_display.width || ya >= (int64_t)g_display.height) {
        return;
    }
    if (xa + wa > (int64_t)g_display.width) { wa = (int64_t)g_display.width - xa; }
    if (ya + ha > (int64_t)g_display.height) { ha = (int64_t)g_display.height - ya; }
    if (wa <= 0 || ha <= 0) {
        return;
    }
    x = (int)xa;
    y = (int)ya;
    w = (int)wa;
    h = (int)ha;

    bool merged = true;
    while (merged) {
        merged = false;
        for (zx_u32 i = 0; i < g_damage_count; i++) {
            rect_t *r = &g_damage[i];
            const bool touch = x <= r->x + r->w && r->x <= x + w &&
                               y <= r->y + r->h && r->y <= y + h;
            if (!touch) {
                continue;
            }
            const int nx = r->x < x ? r->x : x;
            const int ny = r->y < y ? r->y : y;
            const int nr = (r->x + r->w > x + w) ? r->x + r->w : x + w;
            const int nb = (r->y + r->h > y + h) ? r->y + r->h : y + h;
            x = nx;
            y = ny;
            w = nr - nx;
            h = nb - ny;
            g_damage[i] = g_damage[--g_damage_count];
            merged = true;
            break;
        }
    }
    if (g_damage_count < COMP_DAMAGE_MAX) {
        g_damage[g_damage_count].x = x;
        g_damage[g_damage_count].y = y;
        g_damage[g_damage_count].w = w;
        g_damage[g_damage_count].h = h;
        g_damage_count++;
    } else {
        g_damage_full = true; /* safe degradation */
        g_damage_count = 0;
    }
}

static void compose_rect(int rx, int ry, int rw, int rh)
{
    for (int row = 0; row < rh; row++) {
        memset(g_comp + (zx_u64)(ry + row) * g_screen_pitch + (zx_u64)rx * 4u, 0,
               (zx_u64)rw * 4u);
    }
    for (zx_u32 i = g_order_count; i-- > 0;) {
        window_t *win = &g_windows[g_order[i]];
        if (!win->used || !win->visible || win->front < 0) {
            continue;
        }
        const int x0 = win->x > rx ? win->x : rx;
        const int y0 = win->y > ry ? win->y : ry;
        const int x1 = (win->x + (int)win->w) < (rx + rw) ? (win->x + (int)win->w) : (rx + rw);
        const int y1 = (win->y + (int)win->h) < (ry + rh) ? (win->y + (int)win->h) : (ry + rh);
        if (x0 >= x1 || y0 >= y1) {
            continue;
        }
        const zx_u8 *src = (const zx_u8 *)(zx_u64)(win->base + (zx_u64)win->front * win->pitch * win->h);
        for (int y = y0; y < y1; y++) {
            memcpy(g_comp + (zx_u64)y * g_screen_pitch + (zx_u64)x0 * 4u,
                   src + (zx_u64)(y - win->y) * win->pitch + (zx_u64)(x0 - win->x) * 4u,
                   (zx_u64)(x1 - x0) * 4u);
        }
    }
}

static bool present_rect(int x, int y, int w, int h)
{
    zx_display_blit_t blit;
    blit.address = (zx_u64)(zx_u64)g_comp + (zx_u64)y * g_screen_pitch + (zx_u64)x * 4u;
    blit.x = x;
    blit.y = y;
    blit.w = w;
    blit.h = h;
    blit.pitch = g_screen_pitch;
    blit.format = g_display.format;
    return zx_display_present(&blit) == 0;
}

static int flush_damage(void)
{
    if (g_damage_full) {
        compose_rect(0, 0, (int)g_display.width, (int)g_display.height);
        if (!present_rect(0, 0, (int)g_display.width, (int)g_display.height)) {
            return -1; /* keep the pending damage */
        }
        g_damage_full = false;
        return 0;
    }
    while (g_damage_count > 0) {
        const rect_t r = g_damage[g_damage_count - 1];
        compose_rect(r.x, r.y, r.w, r.h);
        if (!present_rect(r.x, r.y, r.w, r.h)) {
            return -1;
        }
        g_damage_count--;
    }
    return 0;
}

static void damage_window(const window_t *w)
{
    damage_add(w->x, w->y, (int)w->w, (int)w->h);
}

/* ---------------------------------------------------------------- */
/* Messaging                                                        */
/* ---------------------------------------------------------------- */
static void send_to_client(int client, comp_msg_t *m)
{
    if (client >= 0 && g_clients[client].used && g_clients[client].wr > 0) {
        (void)comp_send(g_clients[client].wr, m);
    }
}

static void send_error(int client, window_t *w, zx_i64 err)
{
    comp_msg_t m;
    comp_msg_init(&m, COMP_MSG_ERROR);
    m.window = w ? w->id : 0;
    m.error = err;
    send_to_client(client, &m);
}

static void send_release(window_t *w, int buffer)
{
    comp_msg_t m;
    comp_msg_init(&m, COMP_MSG_RELEASE);
    m.window = w->id;
    m.buffer = (zx_u32)buffer;
    send_to_client(w->client, &m);
}

/* ---------------------------------------------------------------- */
/* Operations                                                       */
/* ---------------------------------------------------------------- */
static int handle_create(int client, const comp_msg_t *m)
{
    if (registry_count() >= (int)COMP_MAX_WINDOWS) {
        send_error(client, NULL, COMP_ERR_LIMIT);
        return 0;
    }
    if (m->w <= 0 || m->h <= 0 || (zx_u32)m->w > COMP_MAX_DIM || (zx_u32)m->h > COMP_MAX_DIM ||
        m->pitch < (zx_u32)m->w * 4u || m->format != g_display.format || m->shm_handle == 0) {
        send_error(client, NULL, COMP_ERR_INVALID);
        return 0;
    }
    zx_shm_result_t sr;
    if (zx_shm(ZX_SHM_MAP, m->shm_handle, &sr) < 0) {
        send_error(client, NULL, COMP_ERR_INVALID);
        return 0;
    }
    if (sr.size < (zx_u64)m->pitch * (zx_u64)m->h * COMP_BUFFERS) {
        (void)zx_shm(ZX_SHM_UNMAP, m->shm_handle, 0);
        send_error(client, NULL, COMP_ERR_NOMEM);
        return 0;
    }
    window_t *w = registry_alloc(client);
    if (w == NULL) {
        (void)zx_shm(ZX_SHM_UNMAP, m->shm_handle, 0);
        send_error(client, NULL, COMP_ERR_LIMIT);
        return 0;
    }
    w->shm_id = m->shm_handle;
    w->base = sr.address;
    w->size = sr.size;
    w->w = (zx_u32)m->w;
    w->h = (zx_u32)m->h;
    w->pitch = m->pitch;
    w->format = m->format;
    if (m->x >= 0 && m->y >= 0) {
        w->x = m->x;
        w->y = m->y;
    } else {
        w->x = (zx_i32)g_display.width - (zx_i32)m->w - 24;
        w->y = (zx_i32)g_display.height - (zx_i32)m->h - 64;
    }
    if (w->x + (zx_i32)w->w > (zx_i32)g_display.width)  { w->x = (zx_i32)g_display.width - (zx_i32)w->w; }
    if (w->y + (zx_i32)w->h > (zx_i32)g_display.height) { w->y = (zx_i32)g_display.height - (zx_i32)w->h; }
    if (w->x < 0) w->x = 0;
    if (w->y < 0) w->y = 0;
    order_add_front(w->slot);

    damage_window(w);
    (void)flush_damage();

    comp_msg_t r;
    comp_msg_init(&r, COMP_MSG_CREATED);
    r.window = w->id;
    r.x = w->x;
    r.y = w->y;
    r.w = (zx_i32)w->w;
    r.h = (zx_i32)w->h;
    send_to_client(client, &r);
    return 0;
}

static bool rect_in_window(const window_t *w, const zx_i32 r[4])
{
    return r[0] >= 0 && r[1] >= 0 && r[2] > 0 && r[3] > 0 &&
           (zx_u32)r[0] + (zx_u32)r[2] <= w->w && (zx_u32)r[1] + (zx_u32)r[3] <= w->h;
}

static int handle_commit(window_t *w, const comp_msg_t *m)
{
    if (m->buffer >= COMP_BUFFERS || (int)m->buffer == w->front ||
        m->damage_count == 0 || m->damage_count > COMP_MAX_DAMAGE) {
        send_error(w->client, w, COMP_ERR_INVALID);
        return 0;
    }
    for (zx_u32 i = 0; i < m->damage_count; i++) {
        if (!rect_in_window(w, m->damage[i])) {
            send_error(w->client, w, COMP_ERR_INVALID);
            return 0;
        }
    }
    const int old_front = w->front;
    w->front = (int)m->buffer;
    for (zx_u32 i = 0; i < m->damage_count; i++) {
        damage_add(w->x + m->damage[i][0], w->y + m->damage[i][1],
                   m->damage[i][2], m->damage[i][3]);
    }
    if (flush_damage() != 0) {
        w->front = old_front;
        return 0; /* damage stays pending */
    }
    if (old_front >= 0) {
        send_release(w, old_front); /* no longer displayed */
    }
    return 0;
}

static int handle_move(window_t *w, const comp_msg_t *m)
{
    zx_i32 nx = m->x;
    zx_i32 ny = m->y;
    if (nx < 0) nx = 0;
    if (ny < 0) ny = 0;
    if (nx + (zx_i32)w->w > (zx_i32)g_display.width)  nx = (zx_i32)g_display.width - (zx_i32)w->w;
    if (ny + (zx_i32)w->h > (zx_i32)g_display.height) ny = (zx_i32)g_display.height - (zx_i32)w->h;
    damage_window(w);
    w->x = nx;
    w->y = ny;
    damage_window(w);
    (void)flush_damage();
    return 0;
}

static int handle_zorder(window_t *w, bool raise)
{
    if (raise) {
        order_add_front(w->slot);
    } else {
        order_add_back(w->slot);
    }
    damage_window(w);
    (void)flush_damage();
    return 0;
}

static int handle_visibility(window_t *w, bool visible)
{
    if (w->visible != visible) {
        w->visible = visible;
        damage_window(w);
        (void)flush_damage();
    }
    return 0;
}

static int handle_destroy(window_t *w)
{
    damage_window(w);
    order_remove(w->slot);
    if (w->shm_id != 0) {
        (void)zx_shm(ZX_SHM_UNMAP, w->shm_id, 0);
    }
    comp_msg_t r;
    comp_msg_init(&r, COMP_MSG_DESTROYED);
    r.window = w->id;
    send_to_client(w->client, &r);
    memset(w, 0, sizeof(*w));
    w->front = -1;
    (void)flush_damage();
    return 0;
}

/* Dispatches one message from a client. Returns -1 when the session ends. */
static int process_message(int client, comp_msg_t *m)
{
    window_t *w = window_of_client(client);
    if (m->size != sizeof(comp_msg_t) || m->version != COMP_PROTO_VERSION) {
        send_error(client, w, COMP_ERR_INVALID);
        return 0;
    }
    if (m->type == COMP_MSG_CREATE) {
        if (w != NULL) {
            send_error(client, w, COMP_ERR_STATE);
            return 0;
        }
        return handle_create(client, m);
    }
    if (w == NULL || m->window != w->id) {
        send_error(client, w, COMP_ERR_INVALID); /* never act on another window */
        return 0;
    }
    switch (m->type) {
    case COMP_MSG_COMMIT:   return handle_commit(w, m);
    case COMP_MSG_MOVE:     return handle_move(w, m);
    case COMP_MSG_RAISE:    return handle_zorder(w, true);
    case COMP_MSG_LOWER:    return handle_zorder(w, false);
    case COMP_MSG_SHOW:     return handle_visibility(w, true);
    case COMP_MSG_HIDE:     return handle_visibility(w, false);
    case COMP_MSG_ACK:      return 0;
    case COMP_MSG_DESTROY:  return handle_destroy(w);
    case COMP_MSG_SHUTDOWN: return -1;
    default:
        send_error(client, w, COMP_ERR_INVALID);
        return 0;
    }
}

static void drop_client(int client)
{
    if (client < 0 || !g_clients[client].used) {
        return;
    }
    window_t *w = window_of_client(client);
    if (w != NULL) {
        damage_window(w);
        order_remove(w->slot);
        if (w->shm_id != 0) {
            (void)zx_shm(ZX_SHM_UNMAP, w->shm_id, 0);
        }
        memset(w, 0, sizeof(*w));
        w->front = -1;
        (void)flush_damage();
    }
    if (g_clients[client].rd > 2) {
        (void)zx_close(g_clients[client].rd);
    }
    if (g_clients[client].wr > 2) {
        (void)zx_close(g_clients[client].wr);
    }
    memset(&g_clients[client], 0, sizeof(g_clients[client]));
}

/* ---------------------------------------------------------------- */
/* Startup / teardown                                               */
/* ---------------------------------------------------------------- */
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
        zx_sleep(1);
    }
    return -ZX_EBUSY;
}

static int setup_composition_buffer(void)
{
    g_screen_pitch = g_display.width * 4u;
    const zx_u64 bytes = (zx_u64)g_screen_pitch * g_display.height;
    zx_shm_result_t sr;
    if (zx_shm(ZX_SHM_CREATE, bytes, &sr) < 0) {
        return -1;
    }
    g_comp = (zx_u8 *)sr.address;
    g_comp_shm = sr.handle;
    return 0;
}

static void release_all(void)
{
    for (int i = 0; i < (int)(DEMO_MAX_CLIENTS + 1); i++) {
        if (g_clients[i].used) {
            drop_client(i);
        }
    }
    if (g_comp_shm != 0) {
        (void)zx_shm(ZX_SHM_UNMAP, g_comp_shm, 0);
        g_comp_shm = 0;
    }
    (void)zx_display(ZX_DISPLAY_RELEASE, 0);
}

/* ---------------------------------------------------------------- */
/* Single-client mode                                               */
/* ---------------------------------------------------------------- */
static int run_single(void)
{
    g_clients[0].used = true;
    g_clients[0].rd = 0;
    g_clients[0].wr = 1;
    g_clients[0].pid = (int)zx_getpid();

    comp_msg_t m;
    if (comp_recv(0, &m) != 1 || m.type != COMP_MSG_HELLO || m.version != COMP_PROTO_VERSION) {
        send_error(0, NULL, COMP_ERR_VERSION);
        return 0;
    }
    comp_msg_t welcome;
    comp_msg_init(&welcome, COMP_MSG_WELCOME);
    welcome.x = (zx_i32)g_display.width;
    welcome.y = (zx_i32)g_display.height;
    welcome.w = (zx_i32)g_display.pitch;
    welcome.format = g_display.format;
    send_to_client(0, &welcome);

    for (;;) {
        if (comp_recv(0, &m) != 1) {
            break;
        }
        if (process_message(0, &m) < 0) {
            break;
        }
    }
    return 0;
}

/* ---------------------------------------------------------------- */
/* Demo mode                                                        */
/* ---------------------------------------------------------------- */
typedef struct {
    const char *name;
    int    client;
    zx_u32 event;
    zx_u32 expect;   /* expected message type; 0 = EOF; ~0 = capacity probe */
    zx_i32 move_x, move_y;
} phase_t;

static const zx_u8 g_grays[COMP_MAX_WINDOWS] = { 0x40, 0x70, 0xA0, 0x30 };
static const int g_pos[COMP_MAX_WINDOWS][2] = { { 300, 200 }, { 350, 250 }, { 400, 300 }, { 900, 120 } };
#define DEMO_W 200
#define DEMO_H 150

static const phase_t g_phases[] = {
    { "A create",    0, COMP_EV_CREATE,    COMP_MSG_COMMIT, 0, 0 },
    { "B create",    1, COMP_EV_CREATE,    COMP_MSG_COMMIT, 0, 0 },
    { "C create",    2, COMP_EV_CREATE,    COMP_MSG_COMMIT, 0, 0 },
    { "D create",    3, COMP_EV_CREATE,    COMP_MSG_COMMIT, 0, 0 },
    { "E limit",     4, COMP_EV_CREATE,    ~0u, 0, 0 },
    { "A raise",     0, COMP_EV_RAISE,     COMP_MSG_ACK, 0, 0 },
    { "C lower",     2, COMP_EV_LOWER,     COMP_MSG_ACK, 0, 0 },
    { "C hide",      2, COMP_EV_HIDE,      COMP_MSG_ACK, 0, 0 },
    { "C show move", 2, COMP_EV_SHOW_MOVE, COMP_MSG_COMMIT, 700, 400 },
    { "B destroy",   1, COMP_EV_DESTROY,   COMP_MSG_DESTROYED, 0, 0 },
    { "A crash",     0, COMP_EV_CRASH,     0, 0, 0 },
    { "D destroy",   3, COMP_EV_DESTROY,   COMP_MSG_DESTROYED, 0, 0 },
    { "C destroy",   2, COMP_EV_DESTROY,   COMP_MSG_DESTROYED, 0, 0 },
};

/* Waits for a "go" line from the console. Other lines are skipped so stray
 * input can never desynchronize the scenario. */
static void wait_go(void)
{
    char line[16];
    for (int attempt = 0; attempt < 64; attempt++) {
        int n = 0;
        for (;;) {
            char c;
            const long r = zx_read(0, &c, 1);
            if (r <= 0) {
                return;
            }
            if (c == '\n') {
                break;
            }
            if (n < (int)sizeof(line) - 1) {
                line[n++] = c;
            }
        }
        line[n] = 0;
        if (strcmp(line, "go") == 0) {
            return;
        }
    }
}

/* Spawns one client with its own pipe pair and performs the handshake. */
static int spawn_demo_client(const char *path, int index)
{
    int to_client[2];   /* compositor -> client (the client reads it as stdin) */
    int from_client[2]; /* client -> compositor (the client writes it as stdout) */
    if (zx_pipe(to_client) != 0 || zx_pipe(from_client) != 0) {
        diag("compositor: demo pipe creation failed\n");
        return -1;
    }
    char idx[8];
    itoa(index, idx, 10);
    char gray[8];
    itoa(g_grays[index % COMP_MAX_WINDOWS], gray, 10);
    char xs[8];
    char ys[8];
    itoa(g_pos[index % COMP_MAX_WINDOWS][0], xs, 10);
    itoa(g_pos[index % COMP_MAX_WINDOWS][1], ys, 10);
    char ws[8];
    char hs[8];
    itoa(DEMO_W, ws, 10);
    itoa(DEMO_H, hs, 10);
    char *argv[] = { (char *)path, idx, gray, xs, ys, ws, hs, 0 };
    const long pid = zx_spawn_stdio(path, argv, 0, to_client[0], from_client[1]);
    (void)zx_close(to_client[0]);
    (void)zx_close(from_client[1]);
    if (pid < 0) {
        diag("compositor: demo client exec failed\n");
        (void)zx_close(to_client[1]);
        (void)zx_close(from_client[0]);
        return -1;
    }
    g_clients[index].used = true;
    g_clients[index].rd = from_client[0];
    g_clients[index].wr = to_client[1];
    g_clients[index].pid = (int)pid;

    comp_msg_t m;
    if (comp_recv(from_client[0], &m) != 1 || m.type != COMP_MSG_HELLO) {
        diag("compositor: demo client handshake failed\n");
        return -1;
    }
    comp_msg_t welcome;
    comp_msg_init(&welcome, COMP_MSG_WELCOME);
    welcome.x = (zx_i32)g_display.width;
    welcome.y = (zx_i32)g_display.height;
    welcome.w = (zx_i32)g_display.pitch;
    welcome.format = g_display.format;
    (void)comp_send(to_client[1], &welcome);
    return 0;
}

static int run_demo(const char *path, int client_count)
{
    if (client_count > (int)DEMO_MAX_CLIENTS) {
        client_count = DEMO_MAX_CLIENTS;
    }
    for (int i = 0; i < client_count; i++) {
        if (spawn_demo_client(path, i) != 0) {
            diag("compositor: demo client spawn failed\n");
            return 1;
        }
    }

    for (zx_u32 i = 0; i < sizeof(g_phases) / sizeof(g_phases[0]); i++) {
        const phase_t *ph = &g_phases[i];
        const int ci = ph->client;
        comp_msg_t m;
        comp_msg_init(&m, COMP_MSG_EVENT);
        m.event = ph->event;
        m.x = ph->move_x;
        m.y = ph->move_y;
        send_to_client(ci, &m);

        if (ph->expect == 0) {
            /* crash phase: the client exits, we see EOF and must unregister it */
            if (comp_recv(g_clients[ci].rd, &m) == 1) {
                (void)process_message(ci, &m);
            }
            drop_client(ci);
        } else if (ph->expect == ~0u) {
            /* capacity probe: the CREATE must be rejected with LIMIT */
            const int before = registry_count();
            if (comp_recv(g_clients[ci].rd, &m) == 1) {
                (void)process_message(ci, &m);
            }
            if (registry_count() == before) {
                diag("compositor: capacity limit reached\n");
            } else {
                diag("compositor: capacity probe was NOT limited\n");
            }
        } else {
            for (;;) {
                const int rr = comp_recv(g_clients[ci].rd, &m);
                if (rr != 1) {
                    break;
                }
                (void)process_message(ci, &m);
                if (m.type == ph->expect) {
                    break;
                }
            }
        }
        diag("compositor: phase ");
        diag_num((long)i);
        diag(" ");
        diag(ph->name);
        diag(" ready\n");
        wait_go();
    }
    diag("compositor: demo complete\n");
    return 0;
}

int main(int argc, char **argv, char **envp)
{
    (void)envp;
    memset(g_windows, 0, sizeof(g_windows));
    memset(g_clients, 0, sizeof(g_clients));
    for (int i = 0; i < (int)COMP_MAX_WINDOWS; i++) {
        g_windows[i].front = -1;
    }

    if (acquire_display() != 0) {
        diag("compositor: display acquisition failed\n");
        return 1;
    }
    if (setup_composition_buffer() != 0) {
        diag("compositor: composition buffer allocation failed\n");
        (void)zx_display(ZX_DISPLAY_RELEASE, 0);
        return 1;
    }
    diag("compositor: display acquired\n");

    int rc;
    if (argc >= 2 && strcmp(argv[1], "--demo") == 0) {
        rc = run_demo(argc >= 3 ? argv[2] : "/WINCLIENT.ELF", argc - 2);
    } else {
        rc = run_single();
    }
    release_all();
    diag("compositor: display released, exiting\n");
    return rc;
}
