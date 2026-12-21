#pragma once
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * PS/2 mouse driver (i8042 auxiliary port, IRQ12).
 * Decoding is a pure state machine so it can be unit tested with synthetic
 * byte streams; the driver feeds it from the interrupt handler.
 */

typedef struct {
    uint8_t buf[3];
    uint8_t count;
} mouse_decoder_t;

typedef struct {
    int32_t  dx;
    int32_t  dy;
    uint32_t buttons; /* INPUT_BTN_* */
    bool     overflow_x;
    bool     overflow_y;
} mouse_packet_t;

void mouse_decoder_init(mouse_decoder_t *d);
/* Feeds one byte: 1 = packet decoded into *pkt, 0 = more bytes needed,
 * -1 = byte discarded (packet resynchronized). */
int  mouse_decode(mouse_decoder_t *d, uint8_t byte, mouse_packet_t *pkt);

/* Initializes the auxiliary port and enables mouse reporting.
 * Failure is never fatal: the keyboard keeps working. */
bool mouse_init(void);
bool mouse_present(void);
void mouse_on_irq(void); /* IRQ12 handler */

#ifdef __cplusplus
}
#endif
