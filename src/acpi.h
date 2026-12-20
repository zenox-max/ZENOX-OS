#pragma once
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ACPI_MAX_CPUS   64
#define ACPI_MAX_IOAPICS 8
#define ACPI_MAX_ISOS   32

typedef struct {
    uint32_t apic_id;  /* 8-bit for xAPIC, full id from x2APIC entries */
    uint8_t  enabled;
} acpi_cpu_t;

typedef struct {
    uint8_t  id;
    uint32_t address;
    uint32_t gsi_base;
} acpi_ioapic_t;

typedef struct {
    uint8_t  bus;
    uint8_t  source;
    uint32_t gsi;
    uint16_t flags;    /* MADT ISO flags: bit0 polarity, bit1 trigger */
} acpi_iso_t;

typedef struct {
    bool     rsdp_valid;
    bool     xsdt;
    bool     fadt_valid;
    bool     madt_valid;
    bool     hpet_valid;
    uint8_t  rsdp_revision;
    uint32_t tables_seen;
    uint32_t tables_invalid;

    /* FADT */
    bool     pm1a_valid;
    uint16_t pm1a_cnt_port;
    uint16_t sci_int;
    uint32_t pm_timer_port;
    bool     reset_valid;
    uint8_t  reset_space;    /* GAS address space: 0 memory, 1 I/O */
    uint64_t reset_address;
    uint8_t  reset_value;

    /* MADT */
    bool     lapic_override;
    uint64_t lapic_base;
    uint32_t cpu_count;
    acpi_cpu_t cpus[ACPI_MAX_CPUS];
    uint32_t ioapic_count;
    acpi_ioapic_t ioapics[ACPI_MAX_IOAPICS];
    uint32_t iso_count;
    acpi_iso_t isos[ACPI_MAX_ISOS];

    /* HPET */
    uint8_t  hpet_space;
    uint64_t hpet_base;
    uint32_t hpet_period_fs;
    uint8_t  hpet_comparators;
    uint16_t hpet_min_tick;
    uint8_t  hpet_counter_size;
} acpi_info_t;

/* Discover and validate ACPI tables. Call before paging_init: it walks
 * firmware tables through the boot identity map. */
bool acpi_init(const void *rsdp);
const acpi_info_t *acpi_get(void);

/* Checksum helper, exposed for validation tests. */
bool acpi_checksum_ok(const void *data, uint32_t length);

#ifdef __cplusplus
}
#endif
