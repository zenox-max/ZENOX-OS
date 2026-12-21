#pragma once
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Non-blocking console event from the keyboard or serial queues
 * (KEY_* / ASCII / KEY_NONE). */
int console_input_event(void);

/* Blocking read of at least one and at most len console characters.
 * Usable from a syscall context (interrupts are re-enabled around hlt). */
int console_input_read(char *buf, size_t len);

#ifdef __cplusplus
}
#endif
