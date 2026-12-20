#include "cpu.h"
#include "io.h"
#include "console.h"
#include "string.h"
#include "timer.h"
#include "keyboard.h"
#include "serial.h"

#define PIC1_CMD  0x20
#define PIC1_DATA 0x21
#define PIC2_CMD  0xA0
#define PIC2_DATA 0xA1

typedef struct __attribute__((packed)) {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_mid;
    uint8_t  access;
    uint8_t  granularity;
    uint8_t  base_high;
} gdt_entry_t;

typedef struct __attribute__((packed)) {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t  ist;
    uint8_t  type_attr;
    uint16_t offset_mid;
    uint32_t offset_high;
    uint32_t zero;
} idt_entry_t;

static gdt_entry_t g_gdt[5] __attribute__((aligned(16)));
static idt_entry_t g_idt[256] __attribute__((aligned(16)));

extern void *isr_stub_table[32];
extern void *irq_stub_table[16];

static void gdt_set(int index, uint8_t access, uint8_t granularity)
{
    g_gdt[index].limit_low = 0xFFFF;
    g_gdt[index].base_low = 0;
    g_gdt[index].base_mid = 0;
    g_gdt[index].access = access;
    g_gdt[index].granularity = granularity;
    g_gdt[index].base_high = 0;
}

static void gdt_init(void)
{
    memset(g_gdt, 0, sizeof(g_gdt));
    gdt_set(1, 0x9A, 0xA0); /* 0x08: 64-bit kernel code */
    gdt_set(2, 0x92, 0xC0); /* 0x10: kernel data        */
    gdt_set(3, 0xF2, 0xC0); /* 0x18: user data (future) */
    gdt_set(4, 0xFA, 0xA0); /* 0x20: user code (future) */

    gdtr_t gdtr = { (uint16_t)(sizeof(g_gdt) - 1), (uint64_t)(uintptr_t)g_gdt };
    gdt_flush(&gdtr, 0x08, 0x10);
}

static void idt_set_gate(int vector, const void *handler)
{
    uint64_t addr = (uint64_t)(uintptr_t)handler;
    g_idt[vector].offset_low = (uint16_t)(addr & 0xFFFFu);
    g_idt[vector].selector = 0x08;
    g_idt[vector].ist = 0;
    g_idt[vector].type_attr = 0x8E; /* present, DPL 0, 64-bit interrupt gate */
    g_idt[vector].offset_mid = (uint16_t)((addr >> 16) & 0xFFFFu);
    g_idt[vector].offset_high = (uint32_t)((addr >> 32) & 0xFFFFFFFFu);
    g_idt[vector].zero = 0;
}

static void idt_init(void)
{
    memset(g_idt, 0, sizeof(g_idt));
    for (int i = 0; i < 32; i++) {
        idt_set_gate(i, isr_stub_table[i]);
    }
    for (int i = 0; i < 16; i++) {
        idt_set_gate(32 + i, irq_stub_table[i]);
    }
    idtr_t idtr = { (uint16_t)(sizeof(g_idt) - 1), (uint64_t)(uintptr_t)g_idt };
    idt_load(&idtr);
}

static void pic_remap(void)
{
    /* ICW1: start initialization, ICW4 needed */
    outb(PIC1_CMD, 0x11); io_wait();
    outb(PIC2_CMD, 0x11); io_wait();
    /* ICW2: vector offsets 0x20 and 0x28 */
    outb(PIC1_DATA, 0x20); io_wait();
    outb(PIC2_DATA, 0x28); io_wait();
    /* ICW3: master has slave on IRQ2, slave has cascade identity 2 */
    outb(PIC1_DATA, 0x04); io_wait();
    outb(PIC2_DATA, 0x02); io_wait();
    /* ICW4: 8086/88 mode */
    outb(PIC1_DATA, 0x01); io_wait();
    outb(PIC2_DATA, 0x01); io_wait();
    /* Mask everything; drivers unmask what they need. */
    outb(PIC1_DATA, 0xFF);
    outb(PIC2_DATA, 0xFF);
}

void pic_unmask(uint8_t irq)
{
    if (irq < 8) {
        outb(PIC1_DATA, (uint8_t)(inb(PIC1_DATA) & ~(1u << irq)));
    } else if (irq < 16) {
        outb(PIC2_DATA, (uint8_t)(inb(PIC2_DATA) & ~(1u << (irq - 8))));
    }
}

void pic_mask(uint8_t irq)
{
    if (irq < 8) {
        outb(PIC1_DATA, (uint8_t)(inb(PIC1_DATA) | (1u << irq)));
    } else if (irq < 16) {
        outb(PIC2_DATA, (uint8_t)(inb(PIC2_DATA) | (1u << (irq - 8))));
    }
}

void pic_send_eoi(uint8_t irq)
{
    if (irq >= 8) {
        outb(PIC2_CMD, 0x20);
    }
    outb(PIC1_CMD, 0x20);
}

void cpu_init(void)
{
    gdt_init();
    idt_init();
    pic_remap();
}

void isr_dispatch(interrupt_frame_t *frame)
{
    if (frame->vector < 32) {
        exception_handler(frame);
        return; /* not reached */
    }
    if (frame->vector >= 32 && frame->vector < 48) {
        uint8_t irq = (uint8_t)(frame->vector - 32);
        switch (irq) {
        case 0: timer_on_irq();    break;
        case 1: keyboard_on_irq(); break;
        case 4: serial_on_irq();   break;
        default: break;
        }
        pic_send_eoi(irq);
    }
}

static const char *const g_exception_names[32] = {
    "Divide Error (#DE)",          "Debug (#DB)",              "Non-maskable Interrupt",
    "Breakpoint (#BP)",            "Overflow (#OF)",           "BOUND Range Exceeded (#BR)",
    "Invalid Opcode (#UD)",        "Device Not Available (#NM)","Double Fault (#DF)",
    "Coprocessor Segment Overrun", "Invalid TSS (#TS)",        "Segment Not Present (#NP)",
    "Stack-Segment Fault (#SS)",   "General Protection (#GP)", "Page Fault (#PF)",
    "Reserved (15)",               "x87 Floating-Point (#MF)", "Alignment Check (#AC)",
    "Machine Check (#MC)",         "SIMD Floating-Point (#XM)","Virtualization (#VE)",
    "Control Protection (#CP)",    "Reserved (22)",             "Reserved (23)",
    "Reserved (24)",               "Reserved (25)",             "Reserved (26)",
    "Reserved (27)",               "Hypervisor Injection (#HV)","VMM Communication (#VC)",
    "Security Exception (#SX)",    "Reserved (31)"
};

void exception_handler(interrupt_frame_t *frame)
{
    const char *name = frame->vector < 32 ? g_exception_names[frame->vector] : "Unknown";
    uint64_t cr2 = read_cr2();

    kprintf("\n");
    con_set_color(ZX_COLOR_RED);
    kprintf("!! KERNEL PANIC: unhandled CPU exception %llu - %s\n",
            (unsigned long long)frame->vector, name);
    con_reset_color();
    kprintf("   error code : 0x%016llx\n", (unsigned long long)frame->error_code);
    kprintf("   RIP        : %p   CS : 0x%04llx   RFLAGS : %p\n",
            (void *)(uintptr_t)frame->rip, (unsigned long long)frame->cs,
            (void *)(uintptr_t)frame->rflags);
    kprintf("   RSP        : %p   SS : 0x%04llx   CR2    : %p\n",
            (void *)(uintptr_t)frame->rsp, (unsigned long long)frame->ss,
            (void *)(uintptr_t)cr2);
    kprintf("   RAX : %p   RBX : %p   RCX : %p\n",
            (void *)(uintptr_t)frame->rax, (void *)(uintptr_t)frame->rbx, (void *)(uintptr_t)frame->rcx);
    kprintf("   RDX : %p   RSI : %p   RDI : %p\n",
            (void *)(uintptr_t)frame->rdx, (void *)(uintptr_t)frame->rsi, (void *)(uintptr_t)frame->rdi);
    kprintf("   RBP : %p   R8  : %p   R9  : %p\n",
            (void *)(uintptr_t)frame->rbp, (void *)(uintptr_t)frame->r8, (void *)(uintptr_t)frame->r9);
    kprintf("   R10 : %p   R11 : %p   R12 : %p\n",
            (void *)(uintptr_t)frame->r10, (void *)(uintptr_t)frame->r11, (void *)(uintptr_t)frame->r12);
    kprintf("   R13 : %p   R14 : %p   R15 : %p\n",
            (void *)(uintptr_t)frame->r13, (void *)(uintptr_t)frame->r14, (void *)(uintptr_t)frame->r15);
    kprintf("System halted. Reset or power off the machine.\n");

    for (;;) {
        cpu_cli();
        cpu_hlt();
    }
}
