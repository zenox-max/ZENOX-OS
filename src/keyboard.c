#include "keyboard.h"
#include "io.h"
#include "keys.h"
#include "input.h"
#include "string.h"
#include <stdbool.h>

#define KBD_DATA   0x60
#define KBD_STATUS 0x64

#define KQ_SIZE 64 /* power of two */
static volatile uint8_t  g_kq[KQ_SIZE];
static volatile uint32_t g_kq_head;
static volatile uint32_t g_kq_tail;

static bool g_shift_l, g_shift_r, g_ctrl, g_caps, g_extended;

/* Unified-event decoder state (IRQ side, independent of the char queue). */
static bool g_irq_shift;
static bool g_irq_caps;
static bool g_irq_extended;
static uint16_t g_irq_pressed[128];


/* PS/2 scan code set 1 (translated by the i8042 firmware) */
static const char g_map_normal[128] = {
    [0x01] = 0x1B, [0x02] = '1', [0x03] = '2', [0x04] = '3', [0x05] = '4',
    [0x06] = '5',  [0x07] = '6', [0x08] = '7', [0x09] = '8', [0x0A] = '9',
    [0x0B] = '0',  [0x0C] = '-', [0x0D] = '=', [0x0E] = '\b', [0x0F] = '\t',
    [0x10] = 'q',  [0x11] = 'w', [0x12] = 'e', [0x13] = 'r', [0x14] = 't',
    [0x15] = 'y',  [0x16] = 'u', [0x17] = 'i', [0x18] = 'o', [0x19] = 'p',
    [0x1A] = '[',  [0x1B] = ']', [0x1C] = '\n',
    [0x1E] = 'a',  [0x1F] = 's', [0x20] = 'd', [0x21] = 'f', [0x22] = 'g',
    [0x23] = 'h',  [0x24] = 'j', [0x25] = 'k', [0x26] = 'l', [0x27] = ';',
    [0x28] = '\'', [0x29] = '`', [0x2B] = '\\',
    [0x2C] = 'z',  [0x2D] = 'x', [0x2E] = 'c', [0x2F] = 'v', [0x30] = 'b',
    [0x31] = 'n',  [0x32] = 'm', [0x33] = ',', [0x34] = '.', [0x35] = '/',
    [0x37] = '*',  [0x39] = ' ', [0x4A] = '-', [0x4E] = '+',
};

static const char g_map_shift[128] = {
    [0x01] = 0x1B, [0x02] = '!', [0x03] = '@', [0x04] = '#', [0x05] = '$',
    [0x06] = '%',  [0x07] = '^', [0x08] = '&', [0x09] = '*', [0x0A] = '(',
    [0x0B] = ')',  [0x0C] = '_', [0x0D] = '+', [0x0E] = '\b', [0x0F] = '\t',
    [0x10] = 'Q',  [0x11] = 'W', [0x12] = 'E', [0x13] = 'R', [0x14] = 'T',
    [0x15] = 'Y',  [0x16] = 'U', [0x17] = 'I', [0x18] = 'O', [0x19] = 'P',
    [0x1A] = '{',  [0x1B] = '}', [0x1C] = '\n',
    [0x1E] = 'A',  [0x1F] = 'S', [0x20] = 'D', [0x21] = 'F', [0x22] = 'G',
    [0x23] = 'H',  [0x24] = 'J', [0x25] = 'K', [0x26] = 'L', [0x27] = ':',
    [0x28] = '"',  [0x29] = '~', [0x2B] = '|',
    [0x2C] = 'Z',  [0x2D] = 'X', [0x2E] = 'C', [0x2F] = 'V', [0x30] = 'B',
    [0x31] = 'N',  [0x32] = 'M', [0x33] = '<', [0x34] = '>', [0x35] = '?',
    [0x37] = '*',  [0x39] = ' ', [0x4A] = '-', [0x4E] = '+',
};

static bool kq_push(uint8_t sc)
{
    uint32_t next = (g_kq_head + 1u) & (KQ_SIZE - 1u);
    if (next == g_kq_tail) {
        return false;
    }
    g_kq[g_kq_head] = sc;
    g_kq_head = next;
    return true;
}

static bool kq_pop(uint8_t *out)
{
    uint64_t flags = irq_save();
    if (g_kq_head == g_kq_tail) {
        irq_restore(flags);
        return false;
    }
    *out = g_kq[g_kq_tail];
    g_kq_tail = (g_kq_tail + 1u) & (KQ_SIZE - 1u);
    irq_restore(flags);
    return true;
}

void keyboard_init(void)
{
    /* Drain anything the firmware may have left in the controller. */
    for (int i = 0; i < 32 && (inb(KBD_STATUS) & 0x01u); i++) {
        (void)inb(KBD_DATA);
    }
    g_kq_head = g_kq_tail = 0;
    g_shift_l = g_shift_r = g_ctrl = g_caps = g_extended = false;
    g_irq_shift = g_irq_caps = g_irq_extended = false;
    memset(g_irq_pressed, 0, sizeof(g_irq_pressed));
}

/* Unified input events for the ring-3 interface. This runs in IRQ context
 * with its own modifier state; the character queue below is independent. */
static void keyboard_unified(uint8_t b)
{
    if (b == 0xE0) {
        g_irq_extended = true;
        return;
    }
    if (b == 0xE1) {
        return;
    }
    const bool release = (b & 0x80u) != 0u;
    const uint8_t code = b & 0x7Fu;

    if (g_irq_extended) {
        g_irq_extended = false;
        uint16_t key = 0;
        switch (code) {
        case 0x48: key = KEY_UP; break;
        case 0x50: key = KEY_DOWN; break;
        case 0x4B: key = KEY_LEFT; break;
        case 0x4D: key = KEY_RIGHT; break;
        case 0x47: key = KEY_HOME; break;
        case 0x4F: key = KEY_END; break;
        case 0x53: key = KEY_DELETE; break;
        case 0x49: key = KEY_PGUP; break;
        case 0x51: key = KEY_PGDN; break;
        case 0x1C: key = '\n'; break;
        default: break;
        }
        if (key != 0) {
            input_push_key(key, release ? 0 : 1);
        }
        return;
    }
    switch (code) {
    case 0x2A:
    case 0x36:
        g_irq_shift = !release;
        return;
    case 0x3A:
        if (!release) {
            g_irq_caps = !g_irq_caps;
        }
        return;
    case 0x1D:
        return; /* Ctrl is not reported as a key event */
    default:
        break;
    }
    if (release) {
        if (g_irq_pressed[code] != 0) {
            input_push_key(g_irq_pressed[code], 0);
            g_irq_pressed[code] = 0;
        }
        return;
    }
    char c = g_irq_shift ? g_map_shift[code] : g_map_normal[code];
    if (c == 0) {
        return;
    }
    if (c >= 'a' && c <= 'z' && g_irq_caps) {
        c = (char)(c - 'a' + 'A');
    }
    g_irq_pressed[code] = (uint16_t)(uint8_t)c;
    input_push_key((uint16_t)(uint8_t)c, 1);
}

void keyboard_on_irq(void)
{
    for (;;) {
        const uint8_t st = inb(KBD_STATUS);
        if ((st & 0x01u) == 0u) {
            break;
        }
        if ((st & 0x20u) != 0u) {
            break; /* AUX byte: owned by the mouse driver (IRQ12) */
        }
        const uint8_t b = inb(KBD_DATA);
        (void)kq_push(b);
        keyboard_unified(b);
    }
}

int keyboard_get_event(void)
{
    uint8_t b;
    while (kq_pop(&b)) {
        if (b == 0xE0) {
            g_extended = true;
            continue;
        }
        if (b == 0xE1) {
            continue; /* Pause key prefix; its remaining bytes are ignored below */
        }

        bool release = (b & 0x80u) != 0u;
        uint8_t code = b & 0x7Fu;

        if (g_extended) {
            g_extended = false;
            if (release) {
                continue;
            }
            switch (code) {
            case 0x48: return KEY_UP;
            case 0x50: return KEY_DOWN;
            case 0x4B: return KEY_LEFT;
            case 0x4D: return KEY_RIGHT;
            case 0x47: return KEY_HOME;
            case 0x4F: return KEY_END;
            case 0x53: return KEY_DELETE;
            case 0x49: return KEY_PGUP;
            case 0x51: return KEY_PGDN;
            case 0x1C: return '\n';
            default: continue;
            }
        }

        switch (code) {
        case 0x2A: g_shift_l = !release; continue;
        case 0x36: g_shift_r = !release; continue;
        case 0x1D: g_ctrl = !release;    continue;
        case 0x3A:
            if (!release) {
                g_caps = !g_caps;
            }
            continue;
        case 0x3B:
            if (!release) {
                return KEY_F1;
            }
            continue;
        default:
            break;
        }

        if (release) {
            continue;
        }

        bool shift = g_shift_l || g_shift_r;
        char c = shift ? g_map_shift[code] : g_map_normal[code];
        if (c == 0) {
            continue;
        }
        if (c >= 'a' && c <= 'z' && (g_caps != shift)) {
            c = (char)(c - 'a' + 'A');
        }
        if (g_ctrl) {
            if (c >= 'a' && c <= 'z') {
                c = (char)(c - 'a' + 1);
            } else if (c >= 'A' && c <= 'Z') {
                c = (char)(c - 'A' + 1);
            } else {
                continue;
            }
        }
        if (c == 0x1B) {
            continue;
        }
        return (int)(unsigned char)c;
    }
    return KEY_NONE;
}
