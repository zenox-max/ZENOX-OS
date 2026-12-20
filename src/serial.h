#pragma once
#include <stdbool.h>

void serial_early_init(void);   /* configure COM1 for polled output only      */
void serial_enable_irq(void);   /* unmask the UART receive interrupt (IRQ4)   */
void serial_putc(char c);
void serial_write(const char *s);
void serial_poll(void);        /* drain the UART from process context       */
int  serial_get_event(void);    /* KEY_* / ASCII char / KEY_NONE              */
void serial_on_irq(void);       /* called from the IRQ4 handler               */
