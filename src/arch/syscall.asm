; ZENOX OS - SYSCALL entry and return
;
; On entry (SYSCALL instruction, 64-bit):
;   RCX = return RIP, R11 = saved RFLAGS, RSP = caller stack, IF cleared by FMASK
; The stack is switched to the current thread's kernel stack only when the
; caller was running on a user stack; kernel-originated calls keep their stack
; (aligned) so nested frames are never overwritten.
;
; Arguments follow the ZENOX ABI: RAX = number, RDI/RSI/RDX/R10/R8/R9.
; The C dispatcher uses the Windows x64 ABI, so the arguments are marshalled.
bits 64
default rel

extern syscall_dispatch
extern syscall_bad_return
extern g_kernel_entry_stack
extern g_syscall_saved_rsp
extern g_user_window_start
extern g_user_window_end

section .text align=16

global syscall_entry
syscall_entry:
    mov [rel g_syscall_saved_rsp], rsp

    cmp rsp, [rel g_user_window_start]
    jb .kernel_stack
    cmp rsp, [rel g_user_window_end]
    jae .kernel_stack
    mov rsp, [rel g_kernel_entry_stack]
    jmp .stack_ready
.kernel_stack:
    and rsp, -16            ; keep the saved RSP exact, align the frame

.stack_ready:
    push qword [rel g_syscall_saved_rsp]   ; user RSP
    push r11                              ; user RFLAGS
    push rcx                              ; user RIP

    ; marshal args: C(nr, a1, a2, a3, a4, a5, a6)
    ;   rcx=nr rdx=a1 r8=a2 r9=a3 [rsp+32]=a4 [rsp+40]=a5 [rsp+48]=a6
    push r9                 ; a6
    push r8                 ; a5
    push r10                ; a4
    mov r9, rdx             ; a3
    mov r8, rsi             ; a2
    mov rdx, rdi            ; a1
    mov rcx, rax            ; nr
    sub rsp, 32             ; shadow space
    call syscall_dispatch
    add rsp, 56             ; shadow + three stack args

    pop rcx                 ; return RIP
    pop r11                 ; return RFLAGS
    pop r10                 ; return RSP

    ; Return to user only when the saved context is entirely in the user window.
    cmp r10, [rel g_user_window_start]
    jb .return_kernel
    cmp r10, [rel g_user_window_end]
    jae .return_kernel

    ; Never SYSRET to a kernel (or non-canonical) address.
    mov rdx, [rel g_user_window_start]
    cmp rcx, rdx
    jb .unsafe_return
    mov rdx, [rel g_user_window_end]
    cmp rcx, rdx
    jae .unsafe_return

    ; Sanitize RFLAGS for user mode: no IOPL/TF/NT/RF/VM, interrupts on.
    and r11, ~0x73300
    or r11, 0x200
    mov rsp, r10
    ; REX.W + SYSRET: the 64-bit return form. NASM's plain SYSRET encodes the
    ; 32-bit compatibility form, which truncates RIP to ECX.
    db 0x48, 0x0F, 0x07

.return_kernel:
    push qword 0x10         ; SS
    push r10                ; RSP
    push r11                ; RFLAGS
    push qword 0x08         ; CS
    push rcx                ; RIP
    iretq

.unsafe_return:
    mov rsp, [rel g_kernel_entry_stack]
    mov rcx, rcx            ; RIP already in RCX (first argument)
    call syscall_bad_return
    hlt

; ---------------------------------------------------------------------------
; uint64_t syscall_invoke(uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3,
;                        uint64_t *mask)
; Executes a real SYSCALL, fills *mask with the bits of the callee-saved
; registers that were NOT preserved (0 = all preserved) and returns RAX.
; Windows ABI: rcx=nr, rdx=a1, r8=a2, r9=a3, [rsp+40]=mask pointer.
global syscall_invoke
syscall_invoke:
    mov r10, [rsp + 40]      ; mask pointer (5th argument, before any pushes)
    push rbx
    push rbp
    push rdi
    push rsi
    push r12
    push r13
    push r14
    push r15
    push r10                ; survives SYSCALL via the stack
    mov rax, rcx
    mov rdi, rdx
    mov rsi, r8
    mov rdx, r9
    mov rbx, 0x1111111111111111
    mov rbp, 0x2222222222222222
    mov r12, 0x3333333333333333
    mov r13, 0x4444444444444444
    mov r14, 0x5555555555555555
    mov r15, 0x6666666666666666
    syscall
    pop r10
    xor ecx, ecx
    mov r11, 0x1111111111111111
    cmp rbx, r11
    je .m1
    or ecx, 1
.m1:
    mov r11, 0x2222222222222222
    cmp rbp, r11
    je .m2
    or ecx, 2
.m2:
    mov r11, 0x3333333333333333
    cmp r12, r11
    je .m3
    or ecx, 4
.m3:
    mov r11, 0x4444444444444444
    cmp r13, r11
    je .m4
    or ecx, 8
.m4:
    mov r11, 0x5555555555555555
    cmp r14, r11
    je .m5
    or ecx, 16
.m5:
    mov r11, 0x6666666666666666
    cmp r15, r11
    je .m6
    or ecx, 32
.m6:
    mov [r10], rcx
    pop r15
    pop r14
    pop r13
    pop r12
    pop rsi
    pop rdi
    pop rbp
    pop rbx
    ret
