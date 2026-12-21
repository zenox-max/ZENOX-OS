#include "cpu.h"
#include "io.h"
#include "console.h"
#include "string.h"
#include "fault.h"
#include "irq.h"
#include "process.h"
#include "thread.h"
#include "paging.h"
#include "serial.h"
#include "memory.h"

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

/* 64-bit TSS (ACPI/MultiProcessor style, 104 bytes). */
typedef struct __attribute__((packed)) {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist[7];
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iomap_base;
} tss_t;

_Static_assert(sizeof(tss_t) == 104, "TSS size");

typedef struct {
    uint8_t stack[8192] __attribute__((aligned(16)));
} ist_stack_t;

static gdt_entry_t g_gdt[8] __attribute__((aligned(16)));
static idt_entry_t g_idt[256] __attribute__((aligned(16)));

static tss_t g_tss __attribute__((aligned(16)));
static ist_stack_t g_ist_df;
static ist_stack_t g_ist_nmi;
static ist_stack_t g_ist_mc;

/* Kernel entry stack top for SYSCALL and TSS.rsp0; updated on every switch. */
uint64_t g_kernel_entry_stack;

#define GDT_KERNEL_CODE 0x08
#define GDT_KERNEL_DATA 0x10
#define GDT_TSS_SEL     0x28
#define IST_DF  1
#define IST_NMI 2
#define IST_MC  3

extern void *isr_stub_table[32];
extern void *irq_vector_table[224];
extern uint8_t kernel_stack_top[];

static void gdt_set(int index, uint8_t access, uint8_t granularity)
{
    g_gdt[index].limit_low = 0xFFFF;
    g_gdt[index].base_low = 0;
    g_gdt[index].base_mid = 0;
    g_gdt[index].access = access;
    g_gdt[index].granularity = granularity;
    g_gdt[index].base_high = 0;
}

/* 16-byte 64-bit TSS descriptor spread over two GDT slots. */
static void gdt_set_tss(int index, uint64_t base, uint32_t limit)
{
    g_gdt[index].limit_low = (uint16_t)(limit & 0xFFFFu);
    g_gdt[index].base_low = (uint16_t)(base & 0xFFFFu);
    g_gdt[index].base_mid = (uint8_t)((base >> 16) & 0xFFu);
    g_gdt[index].access = 0x89; /* present, DPL 0, 64-bit TSS (available) */
    g_gdt[index].granularity = (uint8_t)((limit >> 16) & 0x0Fu);
    g_gdt[index].base_high = (uint8_t)((base >> 24) & 0xFFu);

    g_gdt[index + 1].limit_low = (uint16_t)((base >> 32) & 0xFFFFu);
    g_gdt[index + 1].base_low = (uint16_t)((base >> 48) & 0xFFFFu);
    g_gdt[index + 1].base_mid = 0;
    g_gdt[index + 1].access = 0;
    g_gdt[index + 1].granularity = 0;
    g_gdt[index + 1].base_high = 0;
}

static void tss_init(void)
{
    memset(&g_tss, 0, sizeof(g_tss));
    g_tss.iomap_base = (uint16_t)sizeof(tss_t);
    g_tss.ist[IST_DF - 1] = (uint64_t)(uintptr_t)(g_ist_df.stack + sizeof(g_ist_df.stack));
    g_tss.ist[IST_NMI - 1] = (uint64_t)(uintptr_t)(g_ist_nmi.stack + sizeof(g_ist_nmi.stack));
    g_tss.ist[IST_MC - 1] = (uint64_t)(uintptr_t)(g_ist_mc.stack + sizeof(g_ist_mc.stack));
    g_tss.rsp0 = (uint64_t)(uintptr_t)kernel_stack_top;
    g_kernel_entry_stack = g_tss.rsp0;
}

static void gdt_init(void)
{
    memset(g_gdt, 0, sizeof(g_gdt));
    gdt_set(1, 0x9A, 0xA0); /* 0x08: 64-bit kernel code */
    gdt_set(2, 0x92, 0xC0); /* 0x10: kernel data        */
    gdt_set(3, 0xF2, 0xC0); /* 0x18: user data (future) */
    gdt_set(4, 0xFA, 0xA0); /* 0x20: user code (future) */

    tss_init();
    gdt_set_tss(5, (uint64_t)(uintptr_t)&g_tss, (uint32_t)(sizeof(tss_t) - 1u));

    gdtr_t gdtr = { (uint16_t)(sizeof(g_gdt) - 1), (uint64_t)(uintptr_t)g_gdt };
    gdt_flush(&gdtr, GDT_KERNEL_CODE, GDT_KERNEL_DATA);

    __asm__ volatile("ltr %0" : : "r"((uint16_t)GDT_TSS_SEL));
}

static void idt_set_gate(int vector, const void *handler, uint8_t ist)
{
    uint64_t addr = (uint64_t)(uintptr_t)handler;
    g_idt[vector].offset_low = (uint16_t)(addr & 0xFFFFu);
    g_idt[vector].selector = 0x08;
    g_idt[vector].ist = ist;
    g_idt[vector].type_attr = 0x8E; /* present, DPL 0, 64-bit interrupt gate */
    g_idt[vector].offset_mid = (uint16_t)((addr >> 16) & 0xFFFFu);
    g_idt[vector].offset_high = (uint32_t)((addr >> 32) & 0xFFFFFFFFu);
    g_idt[vector].zero = 0;
}

static void idt_init(void)
{
    memset(g_idt, 0, sizeof(g_idt));
    for (int i = 0; i < 32; i++) {
        uint8_t ist = 0;
        if (i == 2) {
            ist = IST_NMI;
        } else if (i == 8) {
            ist = IST_DF;
        } else if (i == 18) {
            ist = IST_MC;
        }
        idt_set_gate(i, isr_stub_table[i], ist);
    }
    for (int i = 0; i < 224; i++) {
        idt_set_gate(32 + i, irq_vector_table[i], 0);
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

void tss_set_rsp0(uint64_t stack_top)
{
    g_tss.rsp0 = stack_top;
    g_kernel_entry_stack = stack_top;
}

uint64_t tss_get_rsp0(void)
{
    return g_tss.rsp0;
}

uint8_t idt_get_ist(uint8_t vector)
{
    return g_idt[vector].ist;
}

void idt_set_ist(uint8_t vector, uint8_t ist)
{
    g_idt[vector].ist = ist & 0x7u;
}

bool cpu_ist_stack_range(uint8_t ist, uint64_t *base, uint64_t *top)
{
    switch (ist) {
    case IST_DF:
        *base = (uint64_t)(uintptr_t)g_ist_df.stack;
        *top = (uint64_t)(uintptr_t)(g_ist_df.stack + sizeof(g_ist_df.stack));
        return true;
    case IST_NMI:
        *base = (uint64_t)(uintptr_t)g_ist_nmi.stack;
        *top = (uint64_t)(uintptr_t)(g_ist_nmi.stack + sizeof(g_ist_nmi.stack));
        return true;
    case IST_MC:
        *base = (uint64_t)(uintptr_t)g_ist_mc.stack;
        *top = (uint64_t)(uintptr_t)(g_ist_mc.stack + sizeof(g_ist_mc.stack));
        return true;
    default:
        return false;
    }
}

void isr_dispatch(interrupt_frame_t *frame)
{
    if (frame->vector == 14 || frame->vector == 13) {
        if (fault_recover(frame)) {
            return; /* probe fault: the frame now resumes the recovery path */
        }
    }
    if (frame->vector < 32) {
        if ((frame->cs & 3u) == 3u) {
            /* A fault from ring 3 terminates the user process; it must never
             * panic the kernel. */
            process_t *p = process_current();
            kprintf("\n[user fault] vector %llu at RIP %p, CR2 %p, error 0x%llx, CS 0x%llx SS 0x%llx, CR3 %p, pid %u - terminating\n",
                    (unsigned long long)frame->vector, (void *)(uintptr_t)frame->rip,
                    (void *)(uintptr_t)read_cr2(), (unsigned long long)frame->error_code,
                    (unsigned long long)frame->cs, (unsigned long long)frame->ss,
                    (void *)(uintptr_t)read_cr3(), (unsigned)p->pid);
            if (p != process_kernel()) {
                process_record_exit(p, 0x8000000000000000ull | frame->vector);
                process_mark_exited(p, 0x8000000000000000ull | frame->vector);
            }
            thread_exit();
        }
        exception_handler(frame);
        return; /* not reached */
    }
    if ((frame->cs & 3u) == 3u) {
        thread_note_user_irq();
    }
    irq_dispatch_vector((uint8_t)frame->vector);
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

static char   g_panic_buf[2048];
static size_t g_panic_len;
static volatile int g_panicking;

static void panic_printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = kvsnprintf(g_panic_buf + g_panic_len, sizeof(g_panic_buf) - g_panic_len, fmt, ap);
    va_end(ap);
    if (n > 0) {
        size_t room = sizeof(g_panic_buf) - g_panic_len;
        g_panic_len += ((size_t)n < room) ? (size_t)n : room - 1u;
    }
}

void exception_handler(interrupt_frame_t *frame)
{
    if (g_panicking) {
        serial_write("\r\n[panic] nested fault while reporting - halted\r\n");
        for (;;) {
            cpu_cli();
            cpu_hlt();
        }
    }
    g_panicking = 1;

    const char *name = frame->vector < 32 ? g_exception_names[frame->vector] : "Unknown";
    uint64_t cr2 = read_cr2();
    uint64_t cr3;
    __asm__ volatile("mov %%cr3, %0" : "=r"(cr3));

    g_panic_len = 0;
    panic_printf("\r\n!! KERNEL PANIC: unhandled CPU exception %llu - %s\r\n",
                 (unsigned long long)frame->vector, name);
    panic_printf("   error code : 0x%016llx\r\n", (unsigned long long)frame->error_code);
    panic_printf("   RIP        : %p   CS : 0x%04llx   RFLAGS : %p\r\n",
                 (void *)(uintptr_t)frame->rip, (unsigned long long)frame->cs,
                 (void *)(uintptr_t)frame->rflags);
    panic_printf("   RSP        : %p   SS : 0x%04llx   CR2    : %p\r\n",
                 (void *)(uintptr_t)frame->rsp, (unsigned long long)frame->ss,
                 (void *)(uintptr_t)cr2);
    panic_printf("   CR3        : %p\r\n", (void *)(uintptr_t)cr3);
    panic_printf("   RAX : %p   RBX : %p   RCX : %p\r\n",
                 (void *)(uintptr_t)frame->rax, (void *)(uintptr_t)frame->rbx,
                 (void *)(uintptr_t)frame->rcx);
    panic_printf("   RDX : %p   RSI : %p   RDI : %p\r\n",
                 (void *)(uintptr_t)frame->rdx, (void *)(uintptr_t)frame->rsi,
                 (void *)(uintptr_t)frame->rdi);
    panic_printf("   RBP : %p   R8  : %p   R9  : %p\r\n",
                 (void *)(uintptr_t)frame->rbp, (void *)(uintptr_t)frame->r8,
                 (void *)(uintptr_t)frame->r9);
    panic_printf("   R10 : %p   R11 : %p   R12 : %p\r\n",
                 (void *)(uintptr_t)frame->r10, (void *)(uintptr_t)frame->r11,
                 (void *)(uintptr_t)frame->r12);
    panic_printf("   R13 : %p   R14 : %p   R15 : %p\r\n",
                 (void *)(uintptr_t)frame->r13, (void *)(uintptr_t)frame->r14,
                 (void *)(uintptr_t)frame->r15);

    if (frame->vector == 14) {
        uint64_t ec = frame->error_code;
        const char *kind;
        if (ec & 0x10u) {
            kind = "instruction fetch from a non-executable page (W^X / NX)";
        } else if ((ec & 0x1u) && (ec & 0x2u)) {
            kind = "write to a read-only page (W^X / protection)";
        } else if ((ec & 0x1u) == 0) {
            kind = "access to a non-present page";
        } else if (ec & 0x8u) {
            kind = "reserved bit set in a page-table entry (kernel bug)";
        } else {
            kind = "protection violation";
        }
        panic_printf("   #PF cause  : %s\r\n", kind);
        panic_printf("   #PF flags  : %s, %s, %s\r\n",
                     (ec & 1u) ? "present" : "not-present",
                     (ec & 2u) ? "write" : "read",
                     (ec & 4u) ? "user" : "kernel");
        const char *owner = fault_guard_owner(cr2);
        if (owner) {
            panic_printf("   hint       : guard page hit (%s) - stack overflow likely\r\n", owner);
        }
    }

    panic_printf("System halted. Reset or power off the machine.\r\n");

    /* Serial first: the framebuffer may be exactly what is broken. */
    serial_write(g_panic_buf);
    con_write_fb_only(g_panic_buf);

    for (;;) {
        cpu_cli();
        cpu_hlt();
    }
}
