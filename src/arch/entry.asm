; ZENOX OS - kernel entry trampoline and dedicated kernel stack
;
; efi_entry() (UEFI phase) calls zenox_entry(&boot_info). We switch from the
; firmware-provided stack to our own guarded stack before running any C kernel
; code, then tail-jump into kernel_main().
bits 64
default rel

extern kernel_main

section .text align=16

global zenox_entry
zenox_entry:                ; rcx = const boot_info_t *
    lea rsp, [rel kernel_stack_top]
    sub rsp, 8              ; fake return-address slot, keeps RSP % 16 == 8
    mov qword [rsp], 0      ; kernel_main never returns
    jmp kernel_main

section .bss

align 4096
global kernel_stack_guard
kernel_stack_guard:
    resb 4096               ; unmapped after paging_init: stack-overflow trap
global kernel_stack_bottom
kernel_stack_bottom:
    resb 65536              ; 64 KiB kernel stack
align 16
global kernel_stack_top
kernel_stack_top:
