#include "apic.h"
#include "paging.h"
#include "memory.h"
#include "cpu.h"
#include "io.h"
#include "string.h"

/* Local APIC register offsets (xAPIC MMIO). */
#define LAPIC_ID          0x020
#define LAPIC_VERSION     0x030
#define LAPIC_TPR         0x080
#define LAPIC_EOI         0x0B0
#define LAPIC_SVR         0x0F0
#define LAPIC_ESR         0x280
#define LAPIC_LVT_ERROR   0x370
#define LAPIC_LVT_LINT0   0x350
#define LAPIC_LVT_LINT1   0x360
#define LAPIC_TIMER_LVT   0x320
#define LAPIC_TIMER_INIT  0x380
#define LAPIC_TIMER_CUR   0x390
#define LAPIC_TIMER_DIV   0x3E0

#define LAPIC_SVR_ENABLE  (1u << 8)
#define LAPIC_LVT_MASKED  (1u << 16)

#define MSR_APIC_BASE     0x1B
#define APIC_BASE_ENABLE  (1ull << 11)
#define APIC_BASE_X2APIC  (1ull << 10)
#define APIC_BASE_MASK    0x0000000FFFFFF000ull

#define IOAPIC_REGSEL 0x00
#define IOAPIC_IOWIN  0x10
#define IOAPIC_REDTBL 0x10

#define IRQ_SPURIOUS_VECTOR 0xFF
#define IRQ_ERROR_VECTOR    0xFE

static apic_info_t g_apic;

static volatile uint32_t *g_lapic;

static uint32_t ioapic_read(uint32_t base, uint32_t reg)
{
    *(volatile uint32_t *)(uintptr_t)base = reg;
    return *(volatile uint32_t *)(uintptr_t)(base + IOAPIC_IOWIN);
}

static void ioapic_write(uint32_t base, uint32_t reg, uint32_t value)
{
    *(volatile uint32_t *)(uintptr_t)base = reg;
    *(volatile uint32_t *)(uintptr_t)(base + IOAPIC_IOWIN) = value;
}

static int ioapic_index_for_gsi(uint32_t gsi, uint32_t *pin_out)
{
    for (uint32_t i = 0; i < g_apic.ioapic_count; i++) {
        uint32_t base = g_apic.ioapic_gsi_base[i];
        uint32_t max_pin = (ioapic_read(g_apic.ioapic_address[i], 1) >> 16) & 0xFFu;
        if (gsi >= base && gsi <= base + max_pin) {
            if (pin_out) {
                *pin_out = gsi - base;
            }
            return (int)i;
        }
    }
    return -1;
}

uint32_t lapic_read(uint32_t reg)
{
    return g_lapic ? g_lapic[reg / 4u] : 0;
}

void lapic_write(uint32_t reg, uint32_t value)
{
    if (g_lapic) {
        g_lapic[reg / 4u] = value;
    }
}

uint32_t apic_id(void)
{
    return g_apic.lapic_id;
}

void lapic_eoi(void)
{
    lapic_write(LAPIC_EOI, 0);
}

bool apic_active(void)
{
    return g_apic.active;
}

const apic_info_t *apic_get(void)
{
    return &g_apic;
}

void apic_error_handler(void)
{
    lapic_write(LAPIC_ESR, 0);
    (void)lapic_read(LAPIC_ESR);
}

static bool cpu_has_apic(void)
{
    uint32_t r[4];
    cpuid_leaf(1, 0, r);
    return (r[3] & (1u << 9)) != 0;
}

static void cpu_apic_features(bool *x2apic, bool *tsc_deadline)
{
    uint32_t r[4];
    cpuid_leaf(1, 0, r);
    *x2apic = (r[2] & (1u << 21)) != 0;
    *tsc_deadline = (r[2] & (1u << 24)) != 0;
}

bool apic_init(const acpi_info_t *acpi)
{
    memset(&g_apic, 0, sizeof(g_apic));
    g_lapic = NULL;

    if (!cpu_has_apic() || !acpi->madt_valid || acpi->ioapic_count == 0) {
        return false;
    }

    /* Device MMIO is not part of the RAM identity map: map it explicitly. */
    if (!paging_map(acpi->lapic_base, acpi->lapic_base, PAGE_SIZE, PTE_WRITE | PTE_NX)) {
        return false;
    }
    for (uint32_t i = 0; i < acpi->ioapic_count && i < 8; i++) {
        if (acpi->ioapics[i].address == 0 ||
            !paging_map(acpi->ioapics[i].address, acpi->ioapics[i].address, PAGE_SIZE,
                        PTE_WRITE | PTE_NX)) {
            return false;
        }
    }

    /* Enable the local APIC in xAPIC (MMIO) mode at the MADT base. */
    uint64_t msr = rdmsr(MSR_APIC_BASE);
    msr &= ~APIC_BASE_MASK;
    msr |= (acpi->lapic_base & APIC_BASE_MASK);
    msr |= APIC_BASE_ENABLE;
    msr &= ~APIC_BASE_X2APIC;
    wrmsr(MSR_APIC_BASE, msr);

    g_lapic = (volatile uint32_t *)(uintptr_t)acpi->lapic_base;
    g_apic.lapic_base = acpi->lapic_base;

    uint32_t version = lapic_read(LAPIC_VERSION);
    if (version == 0 || version == 0xFFFFFFFFu) {
        goto fail;
    }
    g_apic.lapic_version = version & 0xFFu;
    g_apic.lapic_max_lvt = (version >> 16) & 0xFFu;
    g_apic.lapic_id = lapic_read(LAPIC_ID) >> 24;

    bool x2apic = false;
    bool tsc_deadline = false;
    cpu_apic_features(&x2apic, &tsc_deadline);
    g_apic.x2apic_supported = x2apic;
    g_apic.tsc_deadline = tsc_deadline;

    /* Software-enable, flat model, all interrupts accepted at priority 0. */
    lapic_write(LAPIC_TPR, 0);
    lapic_write(LAPIC_SVR, LAPIC_SVR_ENABLE | IRQ_SPURIOUS_VECTOR);

    /* Mask legacy LINT lines (the 8259 is masked when APIC mode is active). */
    lapic_write(LAPIC_LVT_LINT0, LAPIC_LVT_MASKED);
    lapic_write(LAPIC_LVT_LINT1, LAPIC_LVT_MASKED);
    lapic_write(LAPIC_LVT_ERROR, IRQ_ERROR_VECTOR);
    apic_error_handler();
    lapic_write(LAPIC_TIMER_LVT, LAPIC_LVT_MASKED);
    lapic_write(LAPIC_TIMER_INIT, 0);

    /* Take inventory of the I/O APICs. */
    g_apic.ioapic_count = acpi->ioapic_count < 8 ? acpi->ioapic_count : 8;
    g_apic.max_gsi = 0;
    for (uint32_t i = 0; i < g_apic.ioapic_count; i++) {
        g_apic.ioapic_address[i] = acpi->ioapics[i].address;
        g_apic.ioapic_gsi_base[i] = acpi->ioapics[i].gsi_base;
        g_apic.ioapic_id[i] = acpi->ioapics[i].id;
        uint32_t max_pin = (ioapic_read(g_apic.ioapic_address[i], 1) >> 16) & 0xFFu;
        uint32_t top = g_apic.ioapic_gsi_base[i] + max_pin;
        if (top > g_apic.max_gsi) {
            g_apic.max_gsi = top;
        }
        /* Mask every redirection entry until a driver claims it. */
        for (uint32_t pin = 0; pin <= max_pin; pin++) {
            uint32_t reg = IOAPIC_REDTBL + pin * 2;
            uint32_t low = ioapic_read(g_apic.ioapic_address[i], reg);
            ioapic_write(g_apic.ioapic_address[i], reg, low | LAPIC_LVT_MASKED);
        }
    }
    g_apic.iso_count = acpi->iso_count;

    /* APIC takes over: silence the 8259 completely. */
    outb(0x21, 0xFF);
    outb(0xA1, 0xFF);

    g_apic.available = true;
    g_apic.active = true;
    return true;

fail:
    /* Leave the platform exactly as the PIC path expects: LAPIC quiet. */
    if (g_lapic) {
        lapic_write(LAPIC_LVT_LINT0, LAPIC_LVT_MASKED);
        lapic_write(LAPIC_LVT_LINT1, LAPIC_LVT_MASKED);
        lapic_write(LAPIC_TIMER_LVT, LAPIC_LVT_MASKED);
        lapic_write(LAPIC_TIMER_INIT, 0);
        lapic_write(LAPIC_SVR, 0);
        g_lapic = NULL;
    }
    memset(&g_apic, 0, sizeof(g_apic));
    return false;
}

bool ioapic_route(uint32_t gsi, uint8_t vector, uint8_t dest_apic_id,
                  bool level, bool active_low)
{
    uint32_t pin = 0;
    int idx = ioapic_index_for_gsi(gsi, &pin);
    if (idx < 0) {
        return false;
    }
    uint32_t base = g_apic.ioapic_address[idx];
    uint32_t reg = IOAPIC_REDTBL + pin * 2;

    uint32_t low = vector;
    low |= (0u << 8);   /* fixed delivery */
    low |= (0u << 11);  /* physical destination */
    low |= active_low ? (1u << 13) : 0u;
    low |= level ? (1u << 15) : 0u;
    low |= (0u << 16);  /* unmasked */

    uint32_t high = (uint32_t)dest_apic_id << 24;
    ioapic_write(base, reg + 1, high);
    ioapic_write(base, reg, low);
    return true;
}

void ioapic_mask(uint32_t gsi, bool masked)
{
    uint32_t pin = 0;
    int idx = ioapic_index_for_gsi(gsi, &pin);
    if (idx < 0) {
        return;
    }
    uint32_t base = g_apic.ioapic_address[idx];
    uint32_t reg = IOAPIC_REDTBL + pin * 2;
    uint32_t low = ioapic_read(base, reg);
    if (masked) {
        low |= LAPIC_LVT_MASKED;
    } else {
        low &= ~LAPIC_LVT_MASKED;
    }
    ioapic_write(base, reg, low);
}

bool ioapic_gsi_for_isa(uint8_t isa_irq, uint32_t *gsi, bool *level, bool *active_low)
{
    if (isa_irq > 15) {
        return false;
    }
    uint32_t out_gsi = isa_irq;
    bool out_level = (isa_irq == 4); /* the UART IRQ line is level-asserted */
    bool out_low = false;

    const acpi_info_t *acpi = acpi_get();
    for (uint32_t i = 0; i < acpi->iso_count; i++) {
        const acpi_iso_t *iso = &acpi->isos[i];
        if (iso->bus != 0 || iso->source != isa_irq) {
            continue;
        }
        out_gsi = iso->gsi;
        uint8_t polarity = iso->flags & 0x3u;
        uint8_t trigger = (iso->flags >> 2) & 0x3u;
        if (polarity == 1) {
            out_low = false;
        } else if (polarity == 3) {
            out_low = true;
        }
        if (trigger == 1) {
            out_level = false;
        } else if (trigger == 3) {
            out_level = true;
        }
        break;
    }
    *gsi = out_gsi;
    *level = out_level;
    *active_low = out_low;
    return true;
}

/* ------------------------------------------------------------------ */
/* Local APIC timer primitives                                        */
/* ------------------------------------------------------------------ */
void apic_timer_stop(void)
{
    lapic_write(LAPIC_TIMER_INIT, 0);
    lapic_write(LAPIC_TIMER_LVT, LAPIC_LVT_MASKED);
}

void apic_timer_divide(uint8_t divide_cfg)
{
    lapic_write(LAPIC_TIMER_DIV, divide_cfg & 0x0Fu);
}

void apic_timer_init_count(uint32_t count)
{
    lapic_write(LAPIC_TIMER_INIT, count);
}

uint32_t apic_timer_current(void)
{
    return lapic_read(LAPIC_TIMER_CUR);
}

void apic_timer_lvt(uint32_t value)
{
    lapic_write(LAPIC_TIMER_LVT, value);
}

void apic_timer_tsc_deadline(uint64_t tsc_deadline)
{
    wrmsr(0x6E0, tsc_deadline);
}
