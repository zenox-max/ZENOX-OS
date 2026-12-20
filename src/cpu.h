#pragma once
#include <stdint.h>
#include <stdbool.h>

/* Layout must match the push sequence in src/arch/isr.asm. */
typedef struct __attribute__((packed)) {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t vector, error_code;
    uint64_t rip, cs, rflags, rsp, ss;
} interrupt_frame_t;

typedef struct __attribute__((packed)) {
    uint16_t limit;
    uint64_t base;
} gdtr_t;

typedef struct __attribute__((packed)) {
    uint16_t limit;
    uint64_t base;
} idtr_t;

void cpu_init(void);          /* GDT + IDT + 8259 PIC remap, all IRQs masked */
void pic_unmask(uint8_t irq);
void pic_mask(uint8_t irq);
void pic_send_eoi(uint8_t irq);
void isr_dispatch(interrupt_frame_t *frame);
void exception_handler(interrupt_frame_t *frame) __attribute__((noreturn));

/* TSS / IST */
void     tss_set_rsp0(uint64_t stack_top);
uint64_t tss_get_rsp0(void);
uint8_t  idt_get_ist(uint8_t vector);
void     idt_set_ist(uint8_t vector, uint8_t ist);
bool     cpu_ist_stack_range(uint8_t ist, uint64_t *base, uint64_t *top);

/* Implemented in src/arch/cpu.asm */
void gdt_flush(const gdtr_t *gdtr, uint16_t code_sel, uint16_t data_sel);
void idt_load(const idtr_t *idtr);
void cpuid_leaf(uint32_t leaf, uint32_t subleaf, uint32_t out[4]);
