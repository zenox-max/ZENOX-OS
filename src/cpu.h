#pragma once
#include <stdint.h>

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

/* Implemented in src/arch/cpu.asm */
void gdt_flush(const gdtr_t *gdtr, uint16_t code_sel, uint16_t data_sel);
void idt_load(const idtr_t *idtr);
void cpuid_leaf(uint32_t leaf, uint32_t subleaf, uint32_t out[4]);
