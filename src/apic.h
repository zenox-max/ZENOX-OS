#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "acpi.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool     available;       /* CPU + MADT + usable LAPIC           */
    bool     active;          /* APIC is driving interrupts           */
    bool     x2apic_supported;
    bool     tsc_deadline;    /* IA32_TSC_DEADLINE usable             */
    uint32_t lapic_id;
    uint32_t lapic_version;
    uint32_t lapic_base;
    uint32_t lapic_max_lvt;
    uint32_t ioapic_count;
    uint32_t ioapic_address[8];
    uint32_t ioapic_gsi_base[8];
    uint32_t ioapic_id[8];
    uint32_t max_gsi;
    uint32_t iso_count;
} apic_info_t;

/* Bring up the local APIC and I/O APIC(s) after paging is active. On success
 * the 8259 PIC is masked and APIC delivery is used; on failure the PIC remains
 * the interrupt controller (documented fallback). */
bool apic_init(const acpi_info_t *acpi);
const apic_info_t *apic_get(void);
bool apic_active(void);

uint32_t apic_id(void);
void     lapic_eoi(void);
uint32_t lapic_read(uint32_t reg);
void     lapic_write(uint32_t reg, uint32_t value);

/* I/O APIC routing. gsi is the global system interrupt from the MADT. */
bool     ioapic_route(uint32_t gsi, uint8_t vector, uint8_t dest_apic_id,
                      bool level, bool active_low);
void     ioapic_mask(uint32_t gsi, bool masked);

/* Translate a legacy ISA IRQ to its GSI and bus defaults (MADT overrides
 * applied). Returns false when the GSI cannot be routed. */
bool     ioapic_gsi_for_isa(uint8_t isa_irq, uint32_t *gsi,
                            bool *level, bool *active_low);

/* Local APIC timer primitives (the timer policy lives in timer.cpp). */
void     apic_timer_stop(void);
void     apic_timer_divide(uint8_t divide_cfg);
void     apic_timer_init_count(uint32_t count);
uint32_t apic_timer_current(void);
void     apic_timer_lvt(uint32_t value);
void     apic_timer_tsc_deadline(uint64_t tsc_deadline);
void     apic_error_handler(void);

#ifdef __cplusplus
}
#endif
