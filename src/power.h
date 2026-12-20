#pragma once
#include <stdbool.h>
#include "bootinfo.h"

/* Resolve the ACPI power-management data once, while firmware memory is
 * still identity-mapped and ACPI tables are reachable. */
void power_init(const void *acpi_rsdp);

void power_reboot(void) __attribute__((noreturn));
void power_off(void) __attribute__((noreturn));

/* Returns true and the PM1a control port if ACPI exposes one. */
bool acpi_find_pm1a_cnt(const void *rsdp, uint16_t *port_out);
