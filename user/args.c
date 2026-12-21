/*
 * ZenoxOS argument/environment test program.
 *
 * Validates the initial stack ABI (argc/argv/envp), echoes what it received
 * and exits with a bitmask: 0 = everything consistent, otherwise the failing
 * check. The kernel self-test spawns it with several argument sets and checks
 * the exit status.
 */

typedef unsigned long u64;
typedef long i64;

#include "start.h"

static inline i64 zx_syscall3(i64 nr, i64 a, i64 b, i64 c)
{
    register i64 r10 __asm__("r10") = 0;
    register i64 r8 __asm__("r8") = 0;
    register i64 r9 __asm__("r9") = 0;
    i64 ret;
    __asm__ volatile("syscall"
                     : "=a"(ret), "+D"(a), "+S"(b), "+d"(c), "+r"(r10), "+r"(r8), "+r"(r9)
                     : "0"(nr)
                     : "rcx", "r11", "memory");
    return ret;
}

static u64 slen(const char *s)
{
    u64 n = 0;
    while (s[n]) {
        n++;
    }
    return n;
}

static void puts(const char *s)
{
    (void)zx_syscall3(2, 1, (i64)(u64)s, (i64)slen(s));
}

static void put_u64(u64 v)
{
    char buf[24];
    int n = 0;
    if (v == 0) {
        buf[n++] = '0';
    }
    while (v) {
        buf[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n > 0) {
        char c = buf[--n];
        (void)zx_syscall3(2, 1, (i64)(u64)&c, 1);
    }
}

int main(int argc, char **argv, char **envp)
{
    int errors = 0;
    if (argc < 1) {
        errors |= 1;
    }
    if (argv == 0 || argv[argc] != 0) {
        errors |= 2;
    }
    if (envp == 0) {
        errors |= 4;
    }
    int envc = 0;
    while (envp && envp[envc]) {
        envc++;
        if (envc > 64) {
            errors |= 4;
            break;
        }
    }

    puts("args: argc=");
    put_u64((u64)argc);
    puts(" envc=");
    put_u64((u64)envc);
    puts("\n");
    for (int i = 0; i < argc; i++) {
        if (argv[i] == 0) {
            errors |= 8;
            continue;
        }
        puts("  argv[");
        put_u64((u64)i);
        puts("]=\"");
        puts(argv[i]);
        puts("\"\n");
        if (slen(argv[i]) >= 128) {
            errors |= 16;
        }
    }
    for (int i = 0; i < envc; i++) {
        puts("  envp[");
        put_u64((u64)i);
        puts("]=\"");
        puts(envp[i]);
        puts("\"\n");
        if (slen(envp[i]) >= 128) {
            errors |= 16;
        }
    }
    return errors;
}

ZX_START_ENTRY
