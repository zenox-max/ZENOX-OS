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

; Stack probe for large frames: touch each page the frame will span so the
; unmapped guard page is hit instead of being skipped (stack-clash protection).
; Windows x64 ABI: RAX = frame size, RSP points at the return address.
; R11 is volatile scratch; RSP is left unchanged.
__chkstk:
    push r11
    push rax
    mov r11, rsp
    add r11, 16              ; entry RSP (RAX must stay intact for the caller)
.probe:
    cmp rax, 0x1000
    jb .last
    sub r11, 0x1000
    test dword [r11], 0
    sub rax, 0x1000
    jmp .probe
.last:
    sub r11, rax
    test dword [r11], 0
    pop rax
    pop r11
    ret
