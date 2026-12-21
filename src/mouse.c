#include "mouse.h"
#include "input.h"
#include "io.h"

/*
 * PS/2 mouse on the i8042 auxiliary port.
 * All controller waits are bounded by a cycle deadline; the port is the only
 * hardware access and it is never touched from outside IRQ/init context.
 */

#define PS2_DATA   0x60
#define PS2_STATUS 0x64
#define PS2_CMD    0x64

#define STATUS_OBF 0x01u
#define STATUS_IBF 0x02u
#define STATUS_AUX 0x20u

#define PS2_ACK      0xFAu
#define PS2_RESEND   0xFEu
#define PS2_CMD_AUX  0xD4u

/* ~20 ms at 2.3 GHz; the TSC is uncalibrated early, so this is a bound, not a
 * precise time. */
#define CTRL_TIMEOUT_CYCLES 50000000ull

static bool g_present;
static mouse_decoder_t g_decoder;

static bool ctrl_wait(uint8_t mask, uint8_t value)
{
    const uint64_t deadline = rdtsc() + CTRL_TIMEOUT_CYCLES;
    while (rdtsc() < deadline) {
        if ((inb(PS2_STATUS) & mask) == value) {
            return true;
        }
    }
    return false;
}

static bool ctrl_write_cmd(uint8_t cmd)
{
    if (!ctrl_wait(STATUS_IBF, 0)) {
        return false;
    }
    outb(PS2_CMD, cmd);
    return true;
}

static bool ctrl_write_data(uint8_t data)
{
    if (!ctrl_wait(STATUS_IBF, 0)) {
        return false;
    }
    outb(PS2_DATA, data);
    return true;
}

static int ctrl_read_data(void)
{
    if (!ctrl_wait(STATUS_OBF, STATUS_OBF)) {
        return -1;
    }
    return inb(PS2_DATA);
}

static void flush_output(void)
{
    for (int i = 0; i < 32 && (inb(PS2_STATUS) & STATUS_OBF); i++) {
        (void)inb(PS2_DATA);
    }
}

/* Sends a command to the mouse and waits for its acknowledgement. */
static bool mouse_cmd(uint8_t cmd)
{
    for (int attempt = 0; attempt < 3; attempt++) {
        if (!ctrl_write_cmd(PS2_CMD_AUX) || !ctrl_write_data(cmd)) {
            return false;
        }
        const int r = ctrl_read_data();
        if (r == PS2_ACK) {
            return true;
        }
        if (r != PS2_RESEND) {
            return false;
        }
    }
    return false;
}

bool mouse_init(void)
{
    mouse_decoder_init(&g_decoder);
    g_present = false;

    if (!ctrl_write_cmd(0xA7) || !ctrl_write_cmd(0xAD)) { /* disable AUX + keyboard */
        return false;
    }
    flush_output();

    if (!ctrl_write_cmd(0x20)) { /* read configuration byte */
        return false;
    }
    const int cfg = ctrl_read_data();
    if (cfg < 0) {
        return false;
    }
    /* Keep keyboard IRQ1 and translation; enable IRQ12 and the AUX clock. */
    const uint8_t new_cfg = (uint8_t)((cfg | 0x03u) & ~0x20u);
    if (!ctrl_write_cmd(0x60) || !ctrl_write_data(new_cfg)) {
        return false;
    }
    if (!ctrl_write_cmd(0xAE) || !ctrl_write_cmd(0xA8)) { /* re-enable both ports */
        return false;
    }
    if (!mouse_cmd(0xF6)) { /* set defaults */
        return false;
    }
    if (!mouse_cmd(0xF4)) { /* enable data reporting */
        return false;
    }
    g_present = true;
    return true;
}

bool mouse_present(void)
{
    return g_present;
}

void mouse_decoder_init(mouse_decoder_t *d)
{
    d->count = 0;
}

int mouse_decode(mouse_decoder_t *d, uint8_t byte, mouse_packet_t *pkt)
{
    if (d->count == 0) {
        if ((byte & 0x08u) == 0) {
            return -1; /* first byte must carry the "always 1" sync bit */
        }
    }
    d->buf[d->count++] = byte;
    if (d->count < 3) {
        return 0;
    }
    const uint8_t flags = d->buf[0];
    d->count = 0;

    int32_t dx = d->buf[1];
    int32_t dy = d->buf[2];
    if ((flags & 0x10u) != 0) {
        dx |= ~0xFF; /* sign extend */
    }
    if ((flags & 0x20u) != 0) {
        dy |= ~0xFF;
    }
    pkt->dx = dx;
    pkt->dy = dy;
    pkt->overflow_x = (flags & 0x40u) != 0;
    pkt->overflow_y = (flags & 0x80u) != 0;
    pkt->buttons = 0;
    if (flags & 0x01u) {
        pkt->buttons |= INPUT_BTN_LEFT;
    }
    if (flags & 0x02u) {
        pkt->buttons |= INPUT_BTN_RIGHT;
    }
    if (flags & 0x04u) {
        pkt->buttons |= INPUT_BTN_MIDDLE;
    }
    return 1;
}

void mouse_on_irq(void)
{
    for (;;) {
        const uint8_t st = inb(PS2_STATUS);
        if ((st & STATUS_OBF) == 0) {
            break;
        }
        if ((st & STATUS_AUX) == 0) {
            break; /* keyboard byte: leave it to IRQ1 */
        }
        const uint8_t b = inb(PS2_DATA);
        mouse_packet_t pkt;
        if (mouse_decode(&g_decoder, b, &pkt) != 1) {
            continue;
        }
        const int32_t dx = pkt.overflow_x ? 0 : pkt.dx;
        const int32_t dy = pkt.overflow_y ? 0 : -pkt.dy; /* PS/2 Y grows upwards */
        input_pointer_update(dx, dy, pkt.buttons);
    }
}
