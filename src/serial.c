#include "serial.h"
#include "io.h"
#include "keys.h"

#define COM1 0x3F8

#define RXQ_SIZE 128 /* power of two */
static volatile uint16_t g_rxq[RXQ_SIZE];
static volatile uint32_t g_rx_head;
static volatile uint32_t g_rx_tail;

static int g_esc_state;

static void rx_push(uint16_t ev)
{
    uint32_t next = (g_rx_head + 1u) & (RXQ_SIZE - 1u);
    if (next == g_rx_tail) {
        return; /* queue full: drop the newest event */
    }
    g_rxq[g_rx_head] = ev;
    g_rx_head = next;
}

int serial_get_event(void)
{
    uint64_t flags = irq_save();
    if (g_rx_head == g_rx_tail) {
        irq_restore(flags);
        return KEY_NONE;
    }
    uint16_t ev = g_rxq[g_rx_tail];
    g_rx_tail = (g_rx_tail + 1u) & (RXQ_SIZE - 1u);
    irq_restore(flags);
    return (int)ev;
}

void serial_early_init(void)
{
    outb(COM1 + 1, 0x00); /* interrupts off                 */
    outb(COM1 + 3, 0x80); /* DLAB on                        */
    outb(COM1 + 0, 0x01); /* divisor 1 -> 115200 baud       */
    outb(COM1 + 1, 0x00);
    outb(COM1 + 3, 0x03); /* 8 data bits, no parity, 1 stop */
    outb(COM1 + 2, 0xC7); /* FIFO on, clear, 14-byte trigger*/
    outb(COM1 + 4, 0x0B); /* DTR, RTS, OUT2 (IRQ line gate) */
}

void serial_enable_irq(void)
{
    g_rx_head = g_rx_tail = 0;
    g_esc_state = 0;
    (void)inb(COM1 + 5);
    (void)inb(COM1 + 0);
    outb(COM1 + 1, 0x01); /* received-data-available interrupt */
}

void serial_putc(char c)
{
    while ((inb(COM1 + 5) & 0x20u) == 0u) {
        /* wait for the transmit holding register to drain */
    }
    outb(COM1, (uint8_t)c);
}

void serial_write(const char *s)
{
    while (*s) {
        serial_putc(*s++);
    }
}

/* Decode a byte stream that may contain ANSI CSI key sequences. */
static void rx_byte(uint8_t b)
{
    switch (g_esc_state) {
    case 0:
        if (b == 0x1B) {
            g_esc_state = 1;
            return;
        }
        if (b == 0x0D || b == 0x0A) {
            rx_push('\n');
        } else if (b == 0x7F || b == 0x08) {
            rx_push('\b');
        } else if (b == '\t') {
            rx_push('\t');
        } else if (b >= 0x20 && b < 0x7F) {
            rx_push(b);
        }
        return;

    case 1: /* ESC */
        if (b == '[' || b == 'O') {
            g_esc_state = 2;
        } else {
            g_esc_state = 0;
        }
        return;

    case 2: /* ESC [ */
        g_esc_state = 0;
        switch (b) {
        case 'A': rx_push(KEY_UP);     break;
        case 'B': rx_push(KEY_DOWN);   break;
        case 'C': rx_push(KEY_RIGHT);  break;
        case 'D': rx_push(KEY_LEFT);   break;
        case 'H': rx_push(KEY_HOME);   break;
        case 'F': rx_push(KEY_END);    break;
        case '3': g_esc_state = 3;     break;
        default: break;
        }
        return;

    case 3: /* ESC [ 3 */
        g_esc_state = 0;
        if (b == '~') {
            rx_push(KEY_DELETE);
        }
        return;

    default:
        g_esc_state = 0;
        return;
    }
}

void serial_on_irq(void)
{
    while ((inb(COM1 + 5) & 0x01u) != 0u) {
        uint8_t b = inb(COM1);
        rx_byte(b);
    }
}
