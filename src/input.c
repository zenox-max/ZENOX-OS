#include "input.h"
#include "pointer.h"
#include "gfx.h"
#include "io.h"
#include "thread.h"
#include "timer.h"
#include "string.h"

/*
 * Input event ring and pointer orchestration.
 *
 * Concurrency model (single CPU): producers run in IRQ context, where nothing
 * else can execute; the consumer disables interrupts while it removes an
 * entry. The pointer is drawn on the live framebuffer between presentations;
 * the presenter sets a flag while it is copying so the worker never restores
 * a stale background during that window.
 */

static input_event_t g_ring[INPUT_RING_SIZE];
static volatile uint32_t g_head;
static volatile uint32_t g_tail;
static volatile uint32_t g_overflows;

static pointer_t g_pointer;
static volatile uint32_t g_buttons;
static volatile bool g_pointer_dirty;
static volatile bool g_presenting;
static wait_queue_t g_pointer_wq;

static void input_worker(void *arg);

void input_init(void)
{
    g_head = 0;
    g_tail = 0;
    g_overflows = 0;
    g_buttons = 0;
    g_pointer_dirty = false;
    g_presenting = false;
    wait_queue_init(&g_pointer_wq);

    fb_t *live = (fb_t *)gfx_live_context();
    pointer_init(&g_pointer, live, (int)(live->width / 2u), (int)(live->height / 2u));

    gfx_set_present_hooks(input_present_before, input_present_after);
    (void)thread_create("input", input_worker, NULL);
}

static void ring_push(const input_event_t *ev)
{
    const uint32_t next = (g_head + 1u) % INPUT_RING_SIZE;
    if (next == g_tail) {
        g_overflows++; /* drop the newest event; never overwrite queued ones */
        return;
    }
    g_ring[g_head] = *ev;
    g_head = next;
}

int input_pop(input_event_t *out)
{
    if (out == NULL) {
        return 0;
    }
    const uint64_t flags = irq_save();
    if (g_tail == g_head) {
        irq_restore(flags);
        return 0;
    }
    *out = g_ring[g_tail];
    g_tail = (g_tail + 1u) % INPUT_RING_SIZE;
    irq_restore(flags);
    return 1;
}

uint32_t input_overflow_count(void)
{
    return g_overflows;
}

uint32_t input_pending(void)
{
    const uint64_t flags = irq_save();
    const uint32_t n = (g_head + INPUT_RING_SIZE - g_tail) % INPUT_RING_SIZE;
    irq_restore(flags);
    return n;
}

void input_push_key(uint16_t code, int32_t pressed)
{
    input_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = INPUT_EV_KEY;
    ev.code = code;
    ev.value = pressed ? 1 : 0;
    ev.ticks = (uint32_t)timer_ticks();
    ring_push(&ev);
}

void input_pointer_update(int32_t dx, int32_t dy, uint32_t buttons)
{
    pointer_move(&g_pointer, dx, dy);

    input_event_t ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = INPUT_EV_POINTER;
    ev.x = g_pointer.x;
    ev.y = g_pointer.y;
    ev.dx = dx;
    ev.dy = dy;
    ev.buttons = buttons;
    ev.ticks = (uint32_t)timer_ticks();
    ring_push(&ev);

    const uint32_t changed = buttons ^ g_buttons;
    for (uint32_t bit = INPUT_BTN_LEFT; bit <= INPUT_BTN_MIDDLE; bit <<= 1) {
        if ((changed & bit) != 0) {
            input_event_t bev = ev;
            bev.type = INPUT_EV_BUTTON;
            bev.code = bit;
            bev.value = (buttons & bit) ? 1 : 0;
            bev.dx = 0;
            bev.dy = 0;
            ring_push(&bev);
        }
    }
    g_buttons = buttons;

    g_pointer_dirty = true;
    wait_queue_wake_all(&g_pointer_wq);
}

static void input_worker(void *arg)
{
    (void)arg;
    for (;;) {
        const uint64_t flags = irq_save();
        while (!g_pointer_dirty) {
            wait_queue_wait(&g_pointer_wq);
        }
        g_pointer_dirty = false;
        if (!g_presenting) {
            pointer_redraw(&g_pointer);
        }
        irq_restore(flags);
    }
}

void input_present_before(fb_t *target)
{
    const uint64_t flags = irq_save();
    g_presenting = true;
    if (g_pointer.drawn && target != NULL) {
        /* Let the console repaint the area under the pointer from the back
         * buffer, so the saved background can be refreshed afterwards. */
        fb_damage_add(target, g_pointer.drawn_x, g_pointer.drawn_y, POINTER_W, POINTER_H);
        g_pointer.drawn = false;
    }
    irq_restore(flags);
}

void input_present_after(void)
{
    const uint64_t flags = irq_save();
    pointer_composite(&g_pointer);
    g_presenting = false;
    irq_restore(flags);
}
