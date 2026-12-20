; ZENOX OS - recoverable fault probes
;
; Each probe saves a recovery context, performs one guarded memory access and
; either returns normally (eax = 0) or is resumed at its recovery label by the
; fault handler (eax = 1). The context layout is defined and static-asserted
; in src/fault.c.
bits 64
default rel

extern g_fault_ctx

section .text align=16

%macro PROBE_SAVE 1
    push rbx
    push rbp
    push r12
    push r13
    push r14
    push r15
    mov [rel g_fault_ctx + 0], rsp
    mov [rel g_fault_ctx + 8], rbp
    mov [rel g_fault_ctx + 16], rbx
    mov [rel g_fault_ctx + 24], r12
    mov [rel g_fault_ctx + 32], r13
    mov [rel g_fault_ctx + 40], r14
    mov [rel g_fault_ctx + 48], r15
    pushfq
    pop rax
    mov [rel g_fault_ctx + 56], rax
    lea rax, [rel %1]
    mov [rel g_fault_ctx + 64], rax
    mov dword [rel g_fault_ctx + 72], 1
%endmacro

%macro PROBE_RESTORE 0
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbp
    pop rbx
    ret
%endmacro

; bool fault_probe_read(uint64_t addr)
global fault_probe_read
fault_probe_read:
    PROBE_SAVE .recover
    mov rax, [rcx]
    mov dword [rel g_fault_ctx + 72], 0
    xor eax, eax
    jmp .done
.recover:
    mov dword [rel g_fault_ctx + 72], 0
    mov eax, 1
.done:
    PROBE_RESTORE

; bool fault_probe_write(uint64_t addr, uint64_t value)
global fault_probe_write
fault_probe_write:
    PROBE_SAVE .recover
    mov [rcx], rdx
    mov dword [rel g_fault_ctx + 72], 0
    xor eax, eax
    jmp .done
.recover:
    mov dword [rel g_fault_ctx + 72], 0
    mov eax, 1
.done:
    PROBE_RESTORE

; bool fault_probe_exec(uint64_t addr) - calls addr, which is expected to
; contain a `ret` when execution is permitted.
global fault_probe_exec
fault_probe_exec:
    PROBE_SAVE .recover
    sub rsp, 8                  ; keep the stack 16-byte aligned for the call
    call rcx
    add rsp, 8
    mov dword [rel g_fault_ctx + 72], 0
    xor eax, eax
    jmp .done
.recover:
    mov dword [rel g_fault_ctx + 72], 0
    mov eax, 1
.done:
    PROBE_RESTORE
