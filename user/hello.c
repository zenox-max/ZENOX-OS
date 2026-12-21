/*
 * Minimal ZenoxOS user program: static ELF64, no libc, no runtime.
 *
 * Entry ABI (set by the kernel before the ring-3 transition):
 *   RDI = mode
 *   RSI = probe address (modes 1, 2, 7)
 *   RDX = auxiliary address (mode 4: kernel-visible counter page)
 *
 * Modes:
 *   0 normal: print pid, yield, spin briefly, exit(pid)
 *   1 read a kernel address (must fault)
 *   2 read another process's private page (must fault)
 *   4 spin incrementing the counter page, then exit(pid)
 *   5 quick exit(pid)
 *   6 exercise invalid syscalls and exit with a failure code
 *   7 return from a syscall with an unmapped RSP (must fault)
 *
 * Exercise: SYS_WRITE, SYS_GETPID, SYS_YIELD, SYS_EXIT.
 */

typedef unsigned long u64;
typedef long i64;

static volatile char g_scratch[64]; /* writable data/BSS segment */
static const char g_banner[] = "ZENOX user";

static inline i64 zx_syscall3(i64 nr, i64 a, i64 b, i64 c)
{
    /* The ZenoxOS ABI clobbers the argument registers, so they are declared as
     * read-write operands; RCX/R11 are clobbered by SYSCALL itself. */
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

__attribute__((noreturn)) void _start(i64 mode, u64 probe, u64 aux)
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
    if (mode == 4) {
        /* Counter in the first word, kernel stop flag in the second: the flag
         * is never written by user code, so there is no check/write race. */
        volatile u64 *counter = (volatile u64 *)aux;
        volatile u64 *stop = (volatile u64 *)(aux + 8);
        while (*stop != 0x53544F50ull) {
            *counter = *counter + 1ull;
        }
        zx_exit(zx_getpid());
    }
    if (mode == 5) {
        zx_exit(zx_getpid());
    }
    if (mode == 8) {
        (void)zx_syscall3(5, 2, 0, 0); /* sleep two ticks, then exit */
        zx_exit(zx_getpid());
    }
    if (mode == 6) {
        if (zx_syscall3(999, 0, 0, 0) != -38) { /* -ENOSYS */
            zx_exit(1);
        }
        if (zx_syscall3(2, 1, (i64)0x400000000000ull, 8) != -14) { /* -EFAULT */
            zx_exit(2);
        }
        if (zx_syscall3(2, 9, (i64)(u64)"x", 1) != -9) { /* -EBADF: closed descriptor */
            zx_exit(3);
        }
        if (zx_syscall3(5, 0, 0, 0) != -22) { /* -EINVAL */
            zx_exit(4);
        }
        if (zx_syscall3(3, 999, 0, 0) != -22) { /* -EINVAL */
            zx_exit(5);
        }
        zx_exit(0);
    }
    if (mode == 7) {
        __asm__ volatile("mov %0, %%rsp\n\tmov $0, %%eax\n\tsyscall\n\tpush %%rax"
                         :
                         : "r"(probe)
                         : "memory", "rax", "rcx", "r11");
        zx_exit(99); /* only reached if the bad stack did not fault */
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

    /* Stay runnable for a while so timer preemption is exercised. */
    for (volatile u64 spin = 0; spin < 10000000ull; spin++) {
    }
    zx_yield();
    zx_exit(zx_getpid());
}
