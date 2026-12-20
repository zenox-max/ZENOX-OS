; ZENOX OS - embedded user program (static ELF64)
;
; The ELF is produced by build.ps1 from user/hello.c + user/user.ld and pulled
; into the kernel image here. NASM resolves the path through -I <repo root>.
bits 64
default rel

section .rodata align=16

global user_elf_start
global user_elf_end
global user_elf_size

user_elf_start:
    incbin "build/user/hello.elf"
user_elf_end:

user_elf_size:
    dq user_elf_end - user_elf_start

global user_init_start
global user_init_end
user_init_start:
    incbin "build/user/init.elf"
user_init_end:
