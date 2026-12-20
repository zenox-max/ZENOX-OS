#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "acpi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ZENOX_MAX_CPUS 8

typedef struct {
    uint32_t apic_id;
    uint32_t cpu_index;
    bool     is_bsp;
    bool     enabled;      /* enabled in the MADT                       */
    bool     online;       /* actually executing ZenoxOS code           */
    uint64_t stack_top;    /* prepared stack (APs are not started yet)  */
    uint64_t stack_guard;
} cpu_info_t;

typedef struct {
    uint32_t cpu_count;    /* MADT entries (enabled + disabled)          */
    uint32_t enabled_count;
    uint32_t online_count; /* 1: only the BSP runs                      */
} smp_info_t;

/* Enumerate processors and prepare per-CPU state. Secondary processors are
 * deliberately left parked in firmware; AP startup needs synchronization
 * infrastructure that does not exist yet. */
void smp_init(const acpi_info_t *acpi);
const smp_info_t *smp_get(void);
const cpu_info_t *smp_cpu(uint32_t index);
const cpu_info_t *smp_bsp(void);

#ifdef __cplusplus
}
#endif
