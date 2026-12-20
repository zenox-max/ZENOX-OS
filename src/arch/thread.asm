; ZENOX OS - kernel thread context switching
;
; thread_switch(uint64_t *from_rsp, uint64_t *to_rsp)
;   rcx = &from->rsp, rdx = &to->rsp
;
; Saves the callee-saved registers on the current stack, stores RSP, loads the
; target RSP, restores and returns into the target thread's context. The caller
; (schedule) runs with interrupts disabled, so no interrupt can observe a
; half-switched state.
bits 64
default rel

section .text align=16

global thread_switch
thread_switch:
    push rbp
    push rbx
    push rdi
    push rsi
    push r12
    push r13
    push r14
    push r15
    mov [rcx], rsp
    mov rsp, [rdx]
    pop r15
    pop r14
    pop r13
    pop r12
    pop rsi
    pop rdi
    pop rbx
    pop rbp
    ret

; First code a new thread executes. r12 = entry function, r13 = argument.
; Interrupts are enabled explicitly: a freshly created thread never went
; through schedule(), so it has no saved interrupt state to resume.
global thread_bootstrap
extern thread_exit
thread_bootstrap:
    sti
    mov rcx, r13
    call r12
    call thread_exit
