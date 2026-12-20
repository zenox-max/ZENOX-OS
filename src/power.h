#pragma once
#include <stdbool.h>
#include "bootinfo.h"

void power_reboot(void) __attribute__((noreturn));
void power_off(const boot_info_t *boot) __attribute__((noreturn));

/* Returns true and the PM1a control port if ACPI exposes one. */
bool acpi_find_pm1a_cnt(const void *rsdp, uint16_t *port_out);
