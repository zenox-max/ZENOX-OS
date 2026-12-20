#pragma once
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define IRQ_VECTOR_LEGACY_BASE  32
#define IRQ_VECTOR_LEGACY_END   48
#define IRQ_VECTOR_DYNAMIC_BASE 0x40
#define IRQ_VECTOR_LAPIC_TIMER  0x50
#define IRQ_VECTOR_APIC_ERROR   0xFE
#define IRQ_VECTOR_SPURIOUS     0xFF

#define IRQ_CTRL_NONE 0
#define IRQ_CTRL_PIC  1
#define IRQ_CTRL_APIC 2

typedef void (*irq_handler_t)(void);

typedef struct {
    const char *name;
    irq_handler_t handler;
    uint8_t  controller;
    uint8_t  isa_irq;    /* 0xFF when not an ISA IRQ */
    uint32_t gsi;
    uint64_t count;
} irq_entry_t;

typedef struct {
    uint64_t total;
    uint64_t unhandled;
    uint64_t spurious_apic;
    uint64_t spurious_pic;
    uint64_t idle_samples;
    uint64_t idle_max_cycles;
    uint64_t idle_sum_cycles;
    uint64_t handler_samples;
    uint64_t handler_max_cycles;
    uint64_t handler_sum_cycles;
} irq_stats_t;

void  irq_init(void);
int   irq_attach_isa(uint8_t isa_irq, const char *name, irq_handler_t fn);
/* Registers a legacy 8259 ISA IRQ without touching hardware masks. This is the
 * PIC fallback path used when no APIC is available (and is self-tested). */
int   irq_attach_isa_legacy(uint8_t isa_irq, const char *name, irq_handler_t fn);
int   irq_attach_vector(uint8_t vector, const char *name, irq_handler_t fn, uint8_t controller);
void  irq_detach(int vector);
bool  irq_unmask_isa(uint8_t isa_irq);
void  irq_mask_isa(uint8_t isa_irq);
int   irq_vector_for_isa(uint8_t isa_irq);
const irq_entry_t *irq_entry(uint8_t vector);
void  irq_stats(irq_stats_t *out);
void  irq_note_idle(void);
void  irq_dispatch_vector(uint8_t vector);
/* Post-EOI hook: runs after the controller has been acknowledged, which is
 * where a scheduler may switch contexts. */
void  irq_set_post_eoi_hook(void (*fn)(void));

#ifdef __cplusplus
}
#endif
