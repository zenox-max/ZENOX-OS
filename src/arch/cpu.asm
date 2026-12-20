; ZENOX OS - low-level CPU helpers (NASM, Windows x64 ABI)
bits 64
default rel

section .text align=16

global gdt_flush
global idt_load
global cpuid_leaf
global __chkstk

; void gdt_flush(const gdtr_t *gdtr, uint16_t code_sel, uint16_t data_sel)
;   rcx = gdtr, dx = code selector, r8w = data selector
gdt_flush:
    lgdt [rcx]
    movzx eax, r8w
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    mov ss, ax
    movzx eax, dx
    push rax
    lea rax, [rel .reload_cs]
    push rax
    retfq
.reload_cs:
    ret

; void idt_load(const idtr_t *idtr)
idt_load:
    lidt [rcx]
    ret

; void cpuid_leaf(uint32_t leaf, uint32_t subleaf, uint32_t out[4])
cpuid_leaf:
    push rbx                ; CPUID clobbers EBX, which is callee-saved
    mov r9, r8
    mov eax, ecx
    mov ecx, edx
    cpuid
    mov [r9 + 0], eax
    mov [r9 + 4], ebx
    mov [r9 + 8], ecx
    mov [r9 + 12], edx
    pop rbx
    ret

; Stack probe stub: the firmware stack is already committed, so just return.
__chkstk:
    ret
