#include "acpi.h"
#include "string.h"

/*
 * ACPI table discovery with strict validation. Every table is checked for
 * signature, minimum length, a sane maximum length and its checksum before a
 * single field is trusted. MADT entries are bounded by the table length.
 */

#define ACPI_TABLE_MAX_LEN (16u << 20)

typedef struct __attribute__((packed)) {
    char     signature[8];
    uint8_t  checksum;
    char     oem_id[6];
    uint8_t  revision;
    uint32_t rsdt_address;
} acpi_rsdp_v1_t;

typedef struct __attribute__((packed)) {
    acpi_rsdp_v1_t v1;
    uint32_t length;
    uint64_t xsdt_address;
    uint8_t  extended_checksum;
    uint8_t  reserved[3];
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
} acpi_sdt_t;

static acpi_info_t g_acpi;

static uint16_t rd16(const uint8_t *p)
{
    uint16_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

static uint32_t rd32(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

static uint64_t rd64(const uint8_t *p)
{
    uint64_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

bool acpi_checksum_ok(const void *data, uint32_t length)
{
    const uint8_t *p = (const uint8_t *)data;
    uint8_t sum = 0;
    for (uint32_t i = 0; i < length; i++) {
        sum = (uint8_t)(sum + p[i]);
    }
    return sum == 0;
}

static bool table_valid(const acpi_sdt_t *h, const char *sig)
{
    if (h == NULL || memcmp(h->signature, sig, 4) != 0) {
        return false;
    }
    if (h->length < sizeof(acpi_sdt_t) || h->length > ACPI_TABLE_MAX_LEN) {
        return false;
    }
    return acpi_checksum_ok(h, h->length);
}

static void parse_fadt(const acpi_sdt_t *fadt)
{
    const uint8_t *base = (const uint8_t *)fadt;
    if (fadt->length < 148) {
        g_acpi.tables_invalid++;
        return;
    }
    g_acpi.fadt_valid = true;
    g_acpi.sci_int = rd16(base + 46);

    uint32_t pm1a = rd32(base + 64);
    if (pm1a != 0 && pm1a <= 0xFFFFu) {
        g_acpi.pm1a_cnt_port = (uint16_t)pm1a;
        g_acpi.pm1a_valid = true;
    }
    g_acpi.pm_timer_port = rd32(base + 76);

    if (fadt->length >= 172 + 12) {
        uint8_t space = base[172];
        uint32_t addr32 = rd32(base + 176);
        if (space == 1 && addr32 != 0 && addr32 <= 0xFFFFu) {
            g_acpi.pm1a_cnt_port = (uint16_t)addr32;
            g_acpi.pm1a_valid = true;
        }
    }

    if (fadt->length >= 129) {
        uint8_t space = base[116];
        uint64_t addr = rd64(base + 120);
        uint8_t value = base[128];
        if ((space == 0 || space == 1) && addr != 0) {
            g_acpi.reset_space = space;
            g_acpi.reset_address = addr;
            g_acpi.reset_value = value;
            g_acpi.reset_valid = true;
        }
    }
}

static void parse_madt(const acpi_sdt_t *madt)
{
    const uint8_t *base = (const uint8_t *)madt;
    if (madt->length < 44) {
        g_acpi.tables_invalid++;
        return;
    }
    g_acpi.madt_valid = true;
    g_acpi.lapic_base = rd32(base + 36);
    if (g_acpi.lapic_base == 0) {
        g_acpi.lapic_base = 0xFEE00000ull;
    }

    uint32_t offset = 44;
    while (offset + 2 <= madt->length) {
        const uint8_t *e = base + offset;
        uint8_t type = e[0];
        uint8_t len = e[1];
        if (len < 2 || offset + len > madt->length) {
            g_acpi.tables_invalid++;
            break;
        }
        switch (type) {
        case 0: /* Processor Local APIC */
            if (len >= 8 && g_acpi.cpu_count < ACPI_MAX_CPUS) {
                g_acpi.cpus[g_acpi.cpu_count].apic_id = e[3];
                g_acpi.cpus[g_acpi.cpu_count].enabled = (rd32(e + 4) & 1u) ? 1 : 0;
                g_acpi.cpu_count++;
            }
            break;
        case 1: /* I/O APIC */
            if (len >= 12 && g_acpi.ioapic_count < ACPI_MAX_IOAPICS) {
                acpi_ioapic_t *io = &g_acpi.ioapics[g_acpi.ioapic_count++];
                io->id = e[2];
                io->address = rd32(e + 4);
                io->gsi_base = rd32(e + 8);
            }
            break;
        case 2: /* Interrupt Source Override */
            if (len >= 10 && g_acpi.iso_count < ACPI_MAX_ISOS) {
                acpi_iso_t *iso = &g_acpi.isos[g_acpi.iso_count++];
                iso->bus = e[2];
                iso->source = e[3];
                iso->gsi = rd32(e + 4);
                iso->flags = rd16(e + 8);
            }
            break;
        case 5: /* LAPIC address override */
            if (len >= 12) {
                g_acpi.lapic_base = rd64(e + 4);
                g_acpi.lapic_override = true;
            }
            break;
        case 9: /* x2APIC */
            if (len >= 16 && g_acpi.cpu_count < ACPI_MAX_CPUS) {
                g_acpi.cpus[g_acpi.cpu_count].apic_id = rd32(e + 4);
                g_acpi.cpus[g_acpi.cpu_count].enabled = (rd32(e + 8) & 1u) ? 1 : 0;
                g_acpi.cpu_count++;
            }
            break;
        default:
            break;
        }
        offset += len;
    }
}

static void parse_hpet(const acpi_sdt_t *hpet)
{
    const uint8_t *base = (const uint8_t *)hpet;
    if (hpet->length < 56) {
        g_acpi.tables_invalid++;
        return;
    }
    g_acpi.hpet_space = base[40];
    g_acpi.hpet_base = rd64(base + 44);
    g_acpi.hpet_min_tick = rd16(base + 53);
    g_acpi.hpet_counter_size = 0;
    g_acpi.hpet_comparators = 0;
    g_acpi.hpet_period_fs = 0;
    if (g_acpi.hpet_space == 0 && g_acpi.hpet_base != 0) {
        /* Read the general capabilities register now: firmware memory is
         * still identity-mapped. */
        const volatile uint64_t *cap = (const volatile uint64_t *)(uintptr_t)g_acpi.hpet_base;
        uint64_t caps = *cap;
        g_acpi.hpet_period_fs = (uint32_t)(caps >> 32);
        g_acpi.hpet_comparators = (uint8_t)(((caps >> 8) & 0x1Fu) + 1u);
        g_acpi.hpet_counter_size = (caps & (1ull << 13)) ? 64 : 32;
    }
    g_acpi.hpet_valid = g_acpi.hpet_base != 0 && g_acpi.hpet_period_fs != 0;
}

bool acpi_init(const void *rsdp_ptr)
{
    memset(&g_acpi, 0, sizeof(g_acpi));
    if (rsdp_ptr == NULL) {
        return false;
    }
    const uint8_t *rsdp = (const uint8_t *)rsdp_ptr;
    if (memcmp(rsdp, "RSD PTR ", 8) != 0) {
        return false;
    }
    if (!acpi_checksum_ok(rsdp, 20)) {
        return false;
    }

    const acpi_rsdp_v1_t *v1 = (const acpi_rsdp_v1_t *)rsdp_ptr;
    g_acpi.rsdp_revision = v1->revision;
    uint64_t xsdt_addr = 0;
    uint32_t rsdt_addr = v1->rsdt_address;

    if (v1->revision >= 2) {
        const acpi_rsdp_v2_t *v2 = (const acpi_rsdp_v2_t *)rsdp_ptr;
        if (v2->length < 36 || !acpi_checksum_ok(rsdp, v2->length)) {
            return false;
        }
        xsdt_addr = v2->xsdt_address;
    }
    if (xsdt_addr == 0 && rsdt_addr == 0) {
        return false;
    }
    g_acpi.rsdp_valid = true;

    /* Enumerate all tables through XSDT (preferred) or RSDT. */
    const uint8_t *root = NULL;
    uint32_t entry_size = 4;
    uint32_t root_len = 0;
    if (xsdt_addr != 0) {
        const acpi_sdt_t *xsdt = (const acpi_sdt_t *)(uintptr_t)xsdt_addr;
        if (table_valid(xsdt, "XSDT")) {
            g_acpi.xsdt = true;
            root = (const uint8_t *)(xsdt + 1);
            root_len = xsdt->length - (uint32_t)sizeof(*xsdt);
            entry_size = 8;
        }
    }
    if (root == NULL && rsdt_addr != 0) {
        const acpi_sdt_t *rsdt = (const acpi_sdt_t *)(uintptr_t)(uint64_t)rsdt_addr;
        if (table_valid(rsdt, "RSDT")) {
            root = (const uint8_t *)(rsdt + 1);
            root_len = rsdt->length - (uint32_t)sizeof(*rsdt);
        }
    }
    if (root == NULL) {
        return false;
    }

    const acpi_sdt_t *fadt = NULL;
    const acpi_sdt_t *madt = NULL;
    const acpi_sdt_t *hpet = NULL;

    uint32_t count = root_len / entry_size;
    for (uint32_t i = 0; i < count; i++) {
        uint64_t addr = entry_size == 8 ? rd64(root + i * 8) : (uint64_t)rd32(root + i * 4);
        if (addr == 0) {
            continue;
        }
        const acpi_sdt_t *h = (const acpi_sdt_t *)(uintptr_t)addr;
        if (h->length < sizeof(acpi_sdt_t) || h->length > ACPI_TABLE_MAX_LEN) {
            g_acpi.tables_invalid++;
            continue;
        }
        if (!acpi_checksum_ok(h, h->length)) {
            g_acpi.tables_invalid++;
            continue;
        }
        g_acpi.tables_seen++;
        if (memcmp(h->signature, "FACP", 4) == 0 && fadt == NULL) {
            fadt = h;
        } else if (memcmp(h->signature, "APIC", 4) == 0 && madt == NULL) {
            madt = h;
        } else if (memcmp(h->signature, "HPET", 4) == 0 && hpet == NULL) {
            hpet = h;
        }
    }

    if (fadt) {
        parse_fadt(fadt);
    }
    if (madt) {
        parse_madt(madt);
    }
    if (hpet) {
        parse_hpet(hpet);
    }
    return true;
}

const acpi_info_t *acpi_get(void)
{
    return &g_acpi;
}
