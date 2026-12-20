#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "cpu.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Recoverable fault probes. Each returns true when the access faulted.
 * The last fault's address and error code are kept for diagnostics. */
bool fault_probe_read(uint64_t addr);
bool fault_probe_write(uint64_t addr, uint64_t value);
bool fault_probe_exec(uint64_t addr);

uint64_t fault_last_address(void);
uint64_t fault_last_error(void);
uint64_t fault_recoveries(void);

/* Guard-page registry: lets the panic path name the overflowing stack.
 * Register/unregister with interrupts disabled. */
void        fault_register_guard(uint64_t addr, uint64_t size, const char *owner);
void        fault_unregister_guard(uint64_t addr);
const char *fault_guard_owner(uint64_t addr);

/* Called from isr_dispatch for #PF/#GP. Returns true if the fault was
 * recovered and the interrupted context must be resumed. */
bool fault_recover(interrupt_frame_t *frame);

#ifdef __cplusplus
}
#endif
