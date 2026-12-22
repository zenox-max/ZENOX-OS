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

/* Focus state shared with the input routing below. */
static zx_u32 g_focus_id;
static void focus_set(window_t *w);
static void focus_fallback(void);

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
    if (g_focus_id == 0) {
        focus_set(w); /* first window takes focus */
    }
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
        if (!visible && g_focus_id == w->id) {
            g_focus_id = 0; /* hidden windows cannot keep focus */
            focus_fallback();
        }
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
    const bool was_focused = g_focus_id == w->id;
    memset(w, 0, sizeof(*w));
    w->front = -1;
    (void)flush_damage();
    if (was_focused) {
        g_focus_id = 0;
        focus_fallback();
    }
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
        const bool was_focused = g_focus_id == w->id;
        damage_window(w);
        order_remove(w->slot);
        if (w->shm_id != 0) {
            (void)zx_shm(ZX_SHM_UNMAP, w->shm_id, 0);
        }
        memset(w, 0, sizeof(*w));
        w->front = -1;
        (void)flush_damage();
        if (was_focused) {
            g_focus_id = 0;
            focus_fallback();
        }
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
/* Input routing and focus (M7.3.4)                                  */
/* ---------------------------------------------------------------- */
static int     g_ptr_x = 640;
static int     g_ptr_y = 360;
static int     g_press_slot = -1;
static bool    g_sync_done;
static bool    g_sync_mode;

static window_t *window_by_id(zx_u32 id)
{
    if (id == 0) {
        return NULL;
    }
    for (int i = 0; i < (int)COMP_MAX_WINDOWS; i++) {
        if (g_windows[i].used && g_windows[i].id == id) {
            return &g_windows[i];
        }
    }
    return NULL;
}

/* Topmost visible window containing the point (front to back, clipped). */
static window_t *hit_test(int x, int y)
{
    for (zx_u32 i = 0; i < g_order_count; i++) {
        window_t *w = &g_windows[g_order[i]];
        if (!w->used || !w->visible || w->front < 0) {
            continue;
        }
        const int64_t right = (int64_t)w->x + (int64_t)w->w;
        const int64_t bottom = (int64_t)w->y + (int64_t)w->h;
        if ((int64_t)x >= w->x && (int64_t)y >= w->y && (int64_t)x < right && (int64_t)y < bottom) {
            return w;
        }
    }
    return NULL;
}

static void send_input(window_t *w, zx_u32 kind, zx_u32 code_or_buttons,
                      int lx, int ly, int gx, int gy, int dx, int dy, zx_u64 ticks)
{
    comp_msg_t m;
    comp_msg_init(&m, COMP_MSG_INPUT);
    m.window = w->id;
    m.event = kind;
    m.buffer = code_or_buttons;
    m.x = lx;
    m.y = ly;
    m.w = gx;
    m.h = gy;
    m.damage[0][0] = dx;
    m.damage[0][1] = dy;
    m.error = (zx_i64)ticks;
    send_to_client(w->client, &m);
}

static void send_focus(window_t *w, bool gained)
{
    comp_msg_t m;
    comp_msg_init(&m, gained ? COMP_MSG_FOCUS_GAINED : COMP_MSG_FOCUS_LOST);
    m.window = w->id;
    send_to_client(w->client, &m);
}

/* Focuses a registered window (or clears focus with NULL) and raises it. */
static void focus_set(window_t *w)
{
    const zx_u32 new_id = w ? w->id : 0;
    diag("focus ");
    diag_num((long)new_id);
    diag("\n");
    window_t *old = window_by_id(g_focus_id);
    if (w != NULL) {
        order_add_front(w->slot);
        damage_window(w);
        (void)flush_damage();
    }
    if (old == w) {
        return; /* raised above, but the focus did not change */
    }
    if (old != NULL) {
        send_focus(old, false);
    }
    g_focus_id = new_id;
    if (w != NULL) {
        send_focus(w, true);
    }
}

/* Topmost visible window becomes focused; clears focus when none is left. */
static void focus_fallback(void)
{
    for (zx_u32 i = 0; i < g_order_count; i++) {
        window_t *w = &g_windows[g_order[i]];
        if (w->used && w->visible && w->front >= 0) {
            focus_set(w);
            return;
        }
    }
    focus_set(NULL);
}

static void route_event(const zx_input_event_t *ev)
{
    diag("ev ");
    diag_num(ev->type);
    diag(" ");
    diag_num(ev->code);
    diag(" ");
    diag_num(ev->value);
    diag(" @");
    diag_num(ev->x);
    diag(",");
    diag_num(ev->y);
    diag("\n");
    if (ev->type == ZX_INPUT_KEY) {
        /* The Up arrow is reserved as the demo phase-advance key (the console
         * line editor only does history navigation with it). */
        if (g_sync_mode && ev->value != 0 && ev->code == 0x100u) {
            g_sync_done = true;
            return;
        }
        window_t *w = window_by_id(g_focus_id);
        if (w != NULL) {
            send_input(w, ev->value ? COMP_INPUT_KEY_DOWN : COMP_INPUT_KEY_UP,
                       (zx_u32)ev->code, 0, 0, 0, 0, 0, 0, ev->ticks);
        }
        return;
    }
    if (ev->type == ZX_INPUT_POINTER) {
        g_ptr_x = ev->x;
        g_ptr_y = ev->y;
        window_t *w = g_press_slot >= 0 ? &g_windows[g_press_slot] : hit_test(ev->x, ev->y);
        diag("ptr ");
        diag_num(ev->x);
        diag(",");
        diag_num(ev->y);
        diag(" -> slot ");
        diag_num(w != NULL ? (long)w->slot : -1);
        diag("\n");
        if (w != NULL && w->used) {
            send_input(w, COMP_INPUT_POINTER_MOVE, ev->buttons,
                       ev->x - w->x, ev->y - w->y, ev->x, ev->y, ev->dx, ev->dy, ev->ticks);
        }
        return;
    }
    if (ev->type == ZX_INPUT_BUTTON) {
        window_t *w = NULL;
        if (ev->value) {
            w = hit_test(g_ptr_x, g_ptr_y);
            if (w != NULL) {
                g_press_slot = w->slot;
                focus_set(w); /* click to focus (raises) */
            }
        } else {
            w = g_press_slot >= 0 ? &g_windows[g_press_slot] : NULL;
            g_press_slot = -1;
        }
        if (w != NULL && w->used) {
            send_input(w, ev->value ? COMP_INPUT_BUTTON_DOWN : COMP_INPUT_BUTTON_UP,
                       ev->code, g_ptr_x - w->x, g_ptr_y - w->y, g_ptr_x, g_ptr_y,
                       0, 0, ev->ticks);
        }
        return;
    }
    /* Unknown event types are ignored. */
}

static void pump_input(void)
{
    zx_input_event_t evs[8];
    for (;;) {
        const long n = zx_input_read(evs, 8);
        if (n <= 0) {
            return;
        }
        for (long i = 0; i < n; i++) {
            route_event(&evs[i]);
        }
    }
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
    g_focus_id = 0; /* no focus fallback while tearing down */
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
    { "hover A",      0, 0, 0xFFFFFFFEu, 0, 0 },
    { "hover overlap",1, 0, 0xFFFFFFFEu, 0, 0 },
    { "click A",      0, 0, 0xFFFFFFFEu, 0, 0 },
    { "click B",      1, 0, 0xFFFFFFFEu, 0, 0 },
    { "key to B",     1, 0, 0xFFFFFFFEu, 0, 0 },
    { "outside",      0, 0, 0xFFFFFFFEu, 0, 0 },
    { "hide focused", 1, COMP_EV_HIDE,     COMP_MSG_ACK, 0, 0 },
    { "click C",      2, 0, 0xFFFFFFFEu, 0, 0 },
    { "C destroy",    2, COMP_EV_DESTROY,  COMP_MSG_DESTROYED, 0, 0 },
    { "B destroy",    1, COMP_EV_DESTROY,  COMP_MSG_DESTROYED, 0, 0 },
    { "A crash",      0, COMP_EV_CRASH,    0, 0, 0 },
    { "D destroy",    3, COMP_EV_DESTROY,  COMP_MSG_DESTROYED, 0, 0 },
};

/* Waits for the reserved "go<enter>" key sequence while routing every other
 * input event. Yields between polls: SYS_INPUT is non-blocking by design. */
static void wait_go(void)
{
    g_sync_mode = true;
    g_sync_done = false;
    uint64_t spins = 0;
    while (!g_sync_done) {
        pump_input();
        zx_yield();
        if (++spins > 2000000u) {
            diag("compositor: sync timeout\n");
            break;
        }
    }
    g_sync_mode = false;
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
        if (ph->event != 0) {
            comp_msg_init(&m, COMP_MSG_EVENT);
            m.event = ph->event;
            m.x = ph->move_x;
            m.y = ph->move_y;
            send_to_client(ci, &m);
        }

        if (ph->expect == 0xFFFFFFFEu) {
            /* input phase: injections happen from the harness while we pump */
        } else if (ph->expect == 0) {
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
        diag("compositor: state ptr ");
        diag_num(g_ptr_x);
        diag(",");
        diag_num(g_ptr_y);
        diag(" focus ");
        diag_num((long)g_focus_id);
        diag(" order");
        for (zx_u32 k = 0; k < g_order_count; k++) {
            diag(" ");
            diag_num((long)g_order[k]);
        }
        diag("\n");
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
