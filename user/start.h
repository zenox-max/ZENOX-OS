#pragma once

/*
 * Reusable ZenoxOS user-space startup (no libc).
 *
 * The kernel enters `_start` with RSP pointing at the initial stack block and
 * RSP % 16 == 8 (the C call convention):
 *
 *   RSP -> argc            (8 bytes)
 *          argv[0] ... argv[argc-1], NULL
 *          envp[0] ... envp[envc-1], NULL
 *          NUL-terminated argument and environment strings
 *
 * Define `int main(int argc, char **argv, char **envp)` and put
 * ZX_START_ENTRY after it. `main`'s return value becomes the exit status.
 */
#define ZX_START_ENTRY \
    __attribute__((naked, noreturn)) void _start(void) \
    { \
        __asm__ volatile( \
            "xor %%rbp, %%rbp\n\t" \
            "mov (%%rsp), %%rdi\n\t" \
            "lea 8(%%rsp), %%rsi\n\t" \
            "lea 8(%%rsi,%%rdi,8), %%rdx\n\t" \
            "and $-16, %%rsp\n\t" \
            "call main\n\t" \
            "mov %%eax, %%edi\n\t" \
            "mov $1, %%eax\n\t" \
            "syscall\n\t" \
            "hlt\n\t" \
            : : : "memory"); \
    }
