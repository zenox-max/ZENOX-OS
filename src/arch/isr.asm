; ZENOX OS - exception and interrupt stubs (NASM)
bits 64
default rel

extern isr_dispatch

section .text align=16

%macro ISR_NOERR 1
global isr_stub_%1
isr_stub_%1:
    push qword 0
    push qword %1
    jmp isr_common
%endmacro

%macro ISR_ERR 1
global isr_stub_%1
isr_stub_%1:
    push qword %1
    jmp isr_common
%endmacro

; ---- CPU exceptions 0..31 (vectors with a hardware error code use ISR_ERR) ----
ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR   8
ISR_NOERR 9
ISR_ERR   10
ISR_ERR   11
ISR_ERR   12
ISR_ERR   13
ISR_ERR   14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR   17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_ERR   21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_ERR   29
ISR_ERR   30
ISR_NOERR 31

; ---- generic vectors 32..255 -------------------------------------------------
; Used by legacy PIC IRQs (32..47), the APIC-assigned vectors and reserved
; vectors. The C dispatcher owns routing and EOI policy.
%macro IRQ_VECTOR 1
global irq_vec_%1
irq_vec_%1:
    push qword 0
    push qword %1
    jmp isr_common
%endmacro

%assign i 32
%rep 224
IRQ_VECTOR i
%assign i i+1
%endrep

; Common trampoline: save every general purpose register, call the C
; dispatcher with a pointer to the frame (Windows x64 ABI), then restore.
isr_common:
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15

    mov rcx, rsp          ; interrupt_frame_t *frame
    sub rsp, 32           ; shadow space (RSP is 16-byte aligned here)
    call isr_dispatch
    add rsp, 32

    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax
    add rsp, 16           ; drop vector number and error code
    iretq

section .rdata align=8

global isr_stub_table
isr_stub_table:
%assign i 0
%rep 32
    dq isr_stub_%+i
%assign i i+1
%endrep

%macro IRQ_TABLE_ENTRY 1
    dq irq_vec_%1
%endmacro

global irq_vector_table
irq_vector_table:
%assign i 32
%rep 224
IRQ_TABLE_ENTRY i
%assign i i+1
%endrep
