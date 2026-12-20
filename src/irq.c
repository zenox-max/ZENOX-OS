#include "irq.h"
#include "apic.h"
#include "cpu.h"
#include "io.h"
#include "string.h"

static irq_entry_t g_entries[256];
static irq_stats_t g_stats;
static volatile uint64_t g_idle_tsc;
static volatile int g_idle_waiting;
static void (*g_post_eoi_hook)(void);

void irq_set_post_eoi_hook(void (*fn)(void))
{
    g_post_eoi_hook = fn;
}

void irq_init(void)
{
    memset(g_entries, 0, sizeof(g_entries));
    memset(&g_stats, 0, sizeof(g_stats));
    g_idle_tsc = 0;
    g_idle_waiting = 0;
}

static bool vector_reserved(int v)
{
    return v == IRQ_VECTOR_LAPIC_TIMER || v == IRQ_VECTOR_APIC_ERROR ||
           v == IRQ_VECTOR_SPURIOUS;
}

static int alloc_vector(void)
{
    for (int v = IRQ_VECTOR_DYNAMIC_BASE; v < 256; v++) {
        if (vector_reserved(v)) {
            continue;
        }
        if (g_entries[v].name == NULL) {
            return v;
        }
    }
    return -1;
}

int irq_attach_vector(uint8_t vector, const char *name, irq_handler_t fn, uint8_t controller)
{
    if (vector < 32 || g_entries[vector].name != NULL) {
        return -1;
    }
    g_entries[vector].name = name;
    g_entries[vector].handler = fn;
    g_entries[vector].controller = controller;
    g_entries[vector].isa_irq = 0xFF;
    g_entries[vector].gsi = 0;
    g_entries[vector].count = 0;
    return vector;
}

int irq_attach_isa_legacy(uint8_t isa_irq, const char *name, irq_handler_t fn)
{
    if (isa_irq > 15) {
        return -1;
    }
    int v = IRQ_VECTOR_LEGACY_BASE + isa_irq;
    if (g_entries[v].name != NULL) {
        return -1;
    }
    g_entries[v].name = name;
    g_entries[v].handler = fn;
    g_entries[v].controller = IRQ_CTRL_PIC;
    g_entries[v].isa_irq = isa_irq;
    g_entries[v].gsi = isa_irq;
    return v;
}

int irq_attach_isa(uint8_t isa_irq, const char *name, irq_handler_t fn)
{
    if (isa_irq > 15) {
        return -1;
    }
    for (int v = 32; v < 256; v++) {
        if (g_entries[v].isa_irq == isa_irq && g_entries[v].name != NULL) {
            return -1; /* already claimed */
        }
    }

    if (apic_active()) {
        uint32_t gsi = 0;
        bool level = false;
        bool active_low = false;
        if (!ioapic_gsi_for_isa(isa_irq, &gsi, &level, &active_low)) {
            return -1;
        }
        int v = alloc_vector();
        if (v < 0) {
            return -1;
        }
        if (!ioapic_route(gsi, (uint8_t)v, (uint8_t)apic_id(), level, active_low)) {
            return -1;
        }
        ioapic_mask(gsi, true);
        g_entries[v].name = name;
        g_entries[v].handler = fn;
        g_entries[v].controller = IRQ_CTRL_APIC;
        g_entries[v].isa_irq = isa_irq;
        g_entries[v].gsi = gsi;
        return v;
    }

    return irq_attach_isa_legacy(isa_irq, name, fn);
}

void irq_detach(int vector)
{
    if (vector < 32 || vector > 255) {
        return;
    }
    irq_entry_t *e = &g_entries[vector];
    if (e->name == NULL) {
        return;
    }
    if (e->controller == IRQ_CTRL_APIC) {
        ioapic_mask(e->gsi, true);
    } else if (e->controller == IRQ_CTRL_PIC && e->isa_irq < 16) {
        pic_mask(e->isa_irq);
    }
    memset(e, 0, sizeof(*e));
    e->isa_irq = 0xFF;
}

int irq_vector_for_isa(uint8_t isa_irq)
{
    for (int v = 32; v < 256; v++) {
        if (g_entries[v].name != NULL && g_entries[v].isa_irq == isa_irq) {
            return v;
        }
    }
    return -1;
}

bool irq_unmask_isa(uint8_t isa_irq)
{
    int v = irq_vector_for_isa(isa_irq);
    if (v < 0) {
        return false;
    }
    if (g_entries[v].controller == IRQ_CTRL_APIC) {
        ioapic_mask(g_entries[v].gsi, false);
    } else {
        pic_unmask(isa_irq);
    }
    return true;
}

void irq_mask_isa(uint8_t isa_irq)
{
    int v = irq_vector_for_isa(isa_irq);
    if (v < 0) {
        return;
    }
    if (g_entries[v].controller == IRQ_CTRL_APIC) {
        ioapic_mask(g_entries[v].gsi, true);
    } else {
        pic_mask(isa_irq);
    }
}

const irq_entry_t *irq_entry(uint8_t vector)
{
    return &g_entries[vector];
}

void irq_stats(irq_stats_t *out)
{
    *out = g_stats;
}

void irq_note_idle(void)
{
    g_idle_tsc = rdtsc();
    g_idle_waiting = 1;
}

/* 8259 spurious IRQ7/IRQ15 detection: read the in-service register. */
static bool pic_spurious(uint8_t irq)
{
    if (irq != 7 && irq != 15) {
        return false;
    }
    uint16_t cmd = irq < 8 ? 0x20 : 0xA0;
    outb((uint16_t)(cmd), 0x0B); /* OCW3: read ISR */
    uint8_t isr = inb((uint16_t)cmd);
    return (isr & (1u << (irq & 7u))) == 0;
}

static void dispatch_body(uint8_t vector)
{
    if (vector == IRQ_VECTOR_SPURIOUS) {
        g_stats.spurious_apic++;
        return; /* spurious APIC interrupts must not be acknowledged */
    }

    irq_entry_t *e = &g_entries[vector];

    if (apic_active()) {
        if (e->handler) {
            e->handler();
            e->count++;
            g_stats.total++;
        } else {
            g_stats.unhandled++;
        }
        lapic_eoi();
        return;
    }

    if (vector < IRQ_VECTOR_LEGACY_BASE || vector >= IRQ_VECTOR_LEGACY_END) {
        g_stats.unhandled++;
        return;
    }

    uint8_t isa = (uint8_t)(vector - IRQ_VECTOR_LEGACY_BASE);
    if (pic_spurious(isa)) {
        g_stats.spurious_pic++;
        if (isa == 15) {
            outb(0x20, 0x20); /* slave spurious: acknowledge the master cascade */
        }
        return;
    }
    if (e->handler) {
        e->handler();
        e->count++;
        g_stats.total++;
    } else {
        g_stats.unhandled++;
    }
    pic_send_eoi(isa);
}

void irq_dispatch_vector(uint8_t vector)
{
    const uint64_t entry_tsc = rdtsc();

    if (g_idle_waiting) {
        uint64_t delta = entry_tsc - g_idle_tsc;
        g_idle_waiting = 0;
        g_stats.idle_samples++;
        g_stats.idle_sum_cycles += delta;
        if (delta > g_stats.idle_max_cycles) {
            g_stats.idle_max_cycles = delta;
        }
    }

    dispatch_body(vector);

    const uint64_t spent = rdtsc() - entry_tsc;
    g_stats.handler_samples++;
    g_stats.handler_sum_cycles += spent;
    if (spent > g_stats.handler_max_cycles) {
        g_stats.handler_max_cycles = spent;
    }

    if (g_post_eoi_hook) {
        g_post_eoi_hook();
    }
}
