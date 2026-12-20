#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TIMER_HZ 100u /* PIT channel 0 tick rate */

void     timer_init(void);
void     timer_on_irq(void);
uint64_t timer_ticks(void);
uint64_t timer_seconds(void);
void     timer_wait_ticks(uint64_t n);
void     timer_calibrate_tsc(void);
uint64_t timer_tsc_khz(void);
bool     timer_uses_apic(void);
bool     timer_uses_tsc_deadline(void);
/* Measures the tick rate against a PIT interrupt window (host-load
 * independent). Returns false when the APIC timer is not in use. */
bool     timer_measure_rate(uint32_t window_pit_ticks, uint32_t *apic_ticks, uint32_t *pit_ticks);

#ifdef __cplusplus
}
#endif
