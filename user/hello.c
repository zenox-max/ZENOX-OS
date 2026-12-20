/*
 * Minimal ZenoxOS user program: static ELF64, no libc, no runtime.
 *
 * Entry ABI (set by the kernel before the ring-3 transition):
 *   RDI = mode   0 = normal, 1 = probe a kernel address, 2 = probe a private VA
 *   RSI = address to probe for modes 1 and 2
 *
 * Exercise: SYS_WRITE, SYS_GETPID, SYS_YIELD, SYS_EXIT.
 */

typedef unsigned long u64;
typedef long i64;

static volatile char g_scratch[64]; /* writable data/BSS segment */
static const char g_banner[] = "ZENOX user";

static inline i64 zx_syscall3(i64 nr, i64 a, i64 b, i64 c){
    register i64 r10 __asm__("r10") = 0;
    i64 ret;
    __asm__ volatile("syscall"
                     : "=a"(ret)
                     : "a"(nr), "D"(a), "S"(b), "d"(c), "r"(r10)
                     : "rcx", "r11", "memory");
    return ret;
}

static i64 zx_write(const char *s, u64 n)
{
    return zx_syscall3(2, 1, (i64)(u64)s, (i64)n);
}

static i64 zx_getpid(void)
{
    return zx_syscall3(0, 0, 0, 0);
}

static i64 zx_yield(void)
{
    return zx_syscall3(4, 0, 0, 0);
}

__attribute__((noreturn)) static void zx_exit(i64 status)
{
    zx_syscall3(1, status, 0, 0);
    for (;;) {
    }
}

static char *append_uint(char *p, u64 v)
{
    char tmp[24];
    int n = 0;
    if (v == 0) {
        tmp[n++] = '0';
    }
    while (v != 0) {
        tmp[n++] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    while (n > 0) {
        *p++ = tmp[--n];
    }
    return p;
}

__attribute__((noreturn)) void _start(i64 mode, u64 probe)
{
    if (mode == 1) {
        volatile u64 value = *(volatile u64 *)probe; /* must fault: kernel page */
        (void)value;
        zx_write("kernel probe did not fault\n", 27);
        zx_exit(99);
    }
    if (mode == 2) {
        volatile u64 value = *(volatile u64 *)probe; /* must fault: other process */
        (void)value;
        zx_write("cross-process probe did not fault\n", 34);
        zx_exit(98);
    }

    char msg[40];
    char *p = msg;
    const char *prefix = g_banner;
    while (*prefix && p < msg + 20) {
        *p++ = *prefix++;
    }
    *p++ = ' ';
    prefix = "pid ";
    while (*prefix) {
        *p++ = *prefix++;
    }
    g_scratch[0] = 'x';
    p = append_uint(p, (u64)zx_getpid());
    *p++ = '\n';
    zx_write(msg, (u64)(p - msg));
    zx_yield();
    zx_exit(zx_getpid());
}
