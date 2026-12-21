#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "fb.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Unified input events.
 *
 * Producers (keyboard/mouse IRQ handlers) capture minimal information and push
 * it into a bounded ring; consumers (ring-3 through SYS_INPUT, the pointer
 * worker) pop it. The layout is shared with user space (user/zx.h) and must
 * stay identical.
 */

#define INPUT_EV_KEY     1u /* keyboard key: code = char / KEY_*, value = 1 press, 0 release */
#define INPUT_EV_POINTER 2u /* pointer movement: dx/dy relative, x/y absolute */
#define INPUT_EV_BUTTON  3u /* pointer button: code = INPUT_BTN_*, value = 1 press, 0 release */

#define INPUT_BTN_LEFT   1u
#define INPUT_BTN_RIGHT  2u
#define INPUT_BTN_MIDDLE 4u

#define INPUT_RING_SIZE 64

typedef struct {
    uint32_t type;
    uint32_t code;
    int32_t  value;
    int32_t  x;
    int32_t  y;
    int32_t  dx;
    int32_t  dy;
    uint32_t buttons; /* current button mask */
    uint32_t ticks;   /* timer ticks when captured */
} input_event_t;

_Static_assert(sizeof(input_event_t) == 36, "input event ABI (mirrored in user/zx.h)");

/* Initializes the ring, the pointer overlay and its worker thread. */
void input_init(void);

/* Producers (IRQ context, no allocation). */
void input_push_key(uint16_t code, int32_t pressed);
void input_pointer_update(int32_t dx, int32_t dy, uint32_t buttons);

/* Consumer. Returns 1 when an event was copied, 0 when the ring is empty.
 * On overflow the newest event is dropped and the overflow counter grows;
 * the ring never corrupts memory and keeps older events in order. */
int input_pop(input_event_t *out);
uint32_t input_overflow_count(void);
uint32_t input_pending(void);

/* Presentation hooks (registered with the renderer). */
void input_present_before(fb_t *target);
void input_present_after(void);

#ifdef __cplusplus
}
#endif
