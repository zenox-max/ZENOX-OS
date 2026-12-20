#include "power.h"
#include "io.h"
#include "string.h"
#include "console.h"

typedef struct __attribute__((packed)) {
    char     signature[8];
    uint8_t  checksum;
    char     oem_id[6];
    uint8_t  revision;
    uint32_t rsdt_address;
} acpi_rsdp_t;

typedef struct __attribute__((packed)) {
    acpi_rsdp_t v1;
    uint32_t    length;
    uint64_t    xsdt_address;
    uint8_t     ext_checksum;
    uint8_t     reserved[3];
} acpi_rsdp_v2_t;

typedef struct __attribute__((packed)) {
    char     signature[4];
    uint32_t length;
    uint8_t  revision;
    uint8_t  checksum;
    char     oem_id[6];
    char     oem_table_id[8];
    uint32_t oem_revision;
    uint32_t creator_id;
    uint32_t creator_revision;
} acpi_sdt_header_t;

typedef struct __attribute__((packed)) {
    uint8_t  address_space_id;
    uint8_t  register_bit_width;
    uint8_t  register_bit_offset;
    uint8_t  access_width;
    uint64_t address;
} acpi_gas_t;

#define FADT_PM1A_CNT_BLK   64u
#define FADT_X_PM1A_CNT_BLK 172u

bool acpi_find_pm1a_cnt(const void *rsdp_ptr, uint16_t *port_out)
{
    if (!rsdp_ptr) {
        return false;
    }
    const uint8_t *rsdp = (const uint8_t *)rsdp_ptr;
    if (memcmp(rsdp, "RSD PTR ", 8) != 0) {
        return false;
    }

    const acpi_sdt_header_t *fadt = NULL;
    uint8_t revision = rsdp[15];

    if (revision >= 2) {
        const acpi_rsdp_v2_t *v2 = (const acpi_rsdp_v2_t *)rsdp_ptr;
        if (v2->xsdt_address != 0) {
            const acpi_sdt_header_t *xsdt = (const acpi_sdt_header_t *)(uintptr_t)v2->xsdt_address;
            uint32_t entries = (xsdt->length - sizeof(acpi_sdt_header_t)) / 8u;
            const uint64_t *ptrs = (const uint64_t *)(xsdt + 1);
            for (uint32_t i = 0; i < entries && i < 128u; i++) {
                const acpi_sdt_header_t *h = (const acpi_sdt_header_t *)(uintptr_t)ptrs[i];
                if (memcmp(h->signature, "FACP", 4) == 0) {
                    fadt = h;
                    break;
                }
            }
        }
    }
    if (!fadt) {
        const acpi_rsdp_t *v1 = (const acpi_rsdp_t *)rsdp_ptr;
        if (v1->rsdt_address != 0) {
            const acpi_sdt_header_t *rsdt = (const acpi_sdt_header_t *)(uintptr_t)(uint64_t)v1->rsdt_address;
            uint32_t entries = (rsdt->length - sizeof(acpi_sdt_header_t)) / 4u;
            const uint32_t *ptrs = (const uint32_t *)(rsdt + 1);
            for (uint32_t i = 0; i < entries && i < 128u; i++) {
                const acpi_sdt_header_t *h = (const acpi_sdt_header_t *)(uintptr_t)(uint64_t)ptrs[i];
                if (memcmp(h->signature, "FACP", 4) == 0) {
                    fadt = h;
                    break;
                }
            }
        }
    }
    if (!fadt) {
        return false;
    }

    uint32_t port = 0;
    if (fadt->length >= FADT_PM1A_CNT_BLK + 4u) {
        memcpy(&port, (const uint8_t *)fadt + FADT_PM1A_CNT_BLK, sizeof(port));
    }
    if (port == 0 && fadt->length >= FADT_X_PM1A_CNT_BLK + sizeof(acpi_gas_t)) {
        acpi_gas_t gas;
        memcpy(&gas, (const uint8_t *)fadt + FADT_X_PM1A_CNT_BLK, sizeof(gas));
        if (gas.address != 0 && gas.address <= 0xFFFFu) {
            port = (uint32_t)gas.address;
        }
    }
    if (port == 0 || port > 0xFFFFu) {
        return false;
    }
    *port_out = (uint16_t)port;
    return true;
}

static uint16_t g_pm1a_cnt;
static bool     g_pm1a_valid;

void power_init(const void *acpi_rsdp)
{
    g_pm1a_valid = acpi_find_pm1a_cnt(acpi_rsdp, &g_pm1a_cnt);
}

void power_off(void)
{
    /* ACPI S5: SLP_TYP = 0 on QEMU/Bochs, SLP_EN = bit 13 -> 0x2000. */
    if (g_pm1a_valid) {
        outw(g_pm1a_cnt, 0x2000);
        for (volatile uint32_t i = 0; i < 2000000u; i++) {
        }
    }

    static const uint16_t fallback_ports[] = { 0x0604, 0xB004, 0x4004 };
    for (size_t i = 0; i < sizeof(fallback_ports) / sizeof(fallback_ports[0]); i++) {
        outw(fallback_ports[i], 0x2000);
        for (volatile uint32_t d = 0; d < 2000000u; d++) {
        }
    }

    kprintf("\n[!!] ACPI power off failed - halting CPU.\n");
    for (;;) {
        cpu_cli();
        cpu_hlt();
    }
}

void power_reboot(void)
{
    cpu_cli();

    /* 1) Pulse the CPU reset line through the 8042 keyboard controller. */
    for (int i = 0; i < 100000 && (inb(0x64) & 0x02u); i++) {
    }
    outb(0x64, 0xFE);

    /* 2) PCI reset control register (ICH/Q35 style chipsets). */
    outb(0xCF9, 0x02);
    outb(0xCF9, 0x06);

    /* 3) Triple fault as a last resort. */
    struct __attribute__((packed)) {
        uint16_t limit;
        uint64_t base;
    } null_idtr = { 0, 0 };
    __asm__ volatile("lidt %0; int3" : : "m"(null_idtr));

    for (;;) {
        cpu_hlt();
    }
}
