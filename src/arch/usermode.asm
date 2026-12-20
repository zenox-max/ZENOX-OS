; ZENOX OS - ring 3 entry
;
; void enter_user_mode(uint64_t rip, uint64_t rsp, uint64_t arg1, uint64_t arg2,
;                      uint64_t arg3)
;   rcx = rip, rdx = rsp, r8 = arg1 (-> RDI), r9 = arg2 (-> RSI),
;   [rsp+40] = arg3 (-> RDX)
;
; Builds a validated IRETQ frame for ring 3 (user code 0x23, user data 0x1B),
; clears every other general-purpose register so no kernel value leaks into
; user mode, and never returns.
bits 64
default rel

section .text align=16

global enter_user_mode
enter_user_mode:
    mov r11, [rsp + 40]     ; arg3
    mov rax, rdx           ; user RSP
    mov r10, rcx           ; user RIP
    push qword 0x1B        ; SS  (user data | 3)
    push rax              ; RSP
    push qword 0x202      ; RFLAGS (IF set, everything else clear)
    push qword 0x23       ; CS  (user code | 3)
    push r10              ; RIP

    mov rdi, r8
    mov rsi, r9
    mov rdx, r11

    xor eax, eax
    xor ebx, ebx
    xor ecx, ecx
    xor ebp, ebp
    xor r8d, r8d
    xor r9d, r9d
    xor r10d, r10d
    xor r11d, r11d
    xor r12d, r12d
    xor r13d, r13d
    xor r14d, r14d
    xor r15d, r15d
    iretq
