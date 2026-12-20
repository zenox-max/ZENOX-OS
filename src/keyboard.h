#pragma once

void keyboard_init(void);
int  keyboard_get_event(void);  /* KEY_* / ASCII char / KEY_NONE */
void keyboard_on_irq(void);     /* called from the IRQ1 handler  */
