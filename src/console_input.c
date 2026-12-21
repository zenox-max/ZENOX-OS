#include "console_input.h"
#include "keyboard.h"
#include "serial.h"
#include "keys.h"
#include "io.h"

int console_input_event(void)
{
    int ev = keyboard_get_event();
    if (ev != KEY_NONE) {
        return ev;
    }
    return serial_get_event();
}

int console_input_read(char *buf, size_t len)
{
    if (buf == NULL || len == 0) {
        return 0;
    }
    size_t n = 0;
    while (n == 0) {
        const int ev = console_input_event();
        if (ev == KEY_NONE) {
            /* Called from a syscall with interrupts masked: sleep until the
             * next interrupt, then retry. The scheduler may preempt here. */
            cpu_sti();
            cpu_hlt();
            cpu_cli();
            continue;
        }
        if (ev < 0 || ev > 0xFF) {
            continue; /* ignore non-character keys */
        }
        buf[n++] = (char)ev;
    }
    while (n < len) {
        const int ev = console_input_event();
        if (ev == KEY_NONE || ev < 0 || ev > 0xFF) {
            break;
        }
        buf[n++] = (char)ev;
    }
    return (int)n;
}
