#include "syscall.h"
#include "console.h"
#include "thread.h"
#include "process.h"
#include "timer.h"
#include "memory.h"
#include "uaccess.h"
#include "paging.h"
#include "io.h"
#include "string.h"
#include "version.h"

extern void syscall_entry(void);

/* Constants and scratch state consumed by src/arch/syscall.asm. */
const uint64_t g_user_window_start = PAGING_USER_BASE;
const uint64_t g_user_window_end = PAGING_USER_BASE + PAGING_USER_WINDOW;
uint64_t g_syscall_saved_rsp;

typedef struct {
    const char *name;
    syscall_fn_t fn;
} syscall_slot_t;

static syscall_slot_t g_syscalls[256];
static uint64_t g_last_exit_status;
static uint64_t g_exit_count;

int syscall_register(uint64_t nr, const char *name, syscall_fn_t fn)
{
    if (nr >= 256 || g_syscalls[nr].fn != NULL || fn == NULL) {
        return -1;
    }
    g_syscalls[nr].name = name;
    g_syscalls[nr].fn = fn;
    return 0;
}

const char *syscall_name(uint64_t nr)
{
    return nr < 256 ? g_syscalls[nr].name : NULL;
}

uint64_t syscall_last_exit_status(void)
{
    return g_last_exit_status;
}

uint64_t syscall_exit_count(void)
{
    return g_exit_count;
}

bool syscall_return_is_safe(uint64_t rip, uint64_t rsp)
{
    return rip >= PAGING_USER_BASE && rip < PAGING_USER_BASE + PAGING_USER_WINDOW &&
           rsp >= PAGING_USER_BASE && rsp < PAGING_USER_BASE + PAGING_USER_WINDOW;
}

/* Fail-closed path used by the assembly return when a user context cannot be
 * returned to safely (never SYSRET to a kernel address). */
void syscall_bad_return(uint64_t rip) __attribute__((noreturn));
void syscall_bad_return(uint64_t rip)
{
    kprintf("\n[!!] unsafe SYSRET target %p rejected - halting\n", (void *)(uintptr_t)rip);
    for (;;) {
        cpu_cli();
        cpu_hlt();
    }
}

/* ---------------------------------------------------------------- */
/* Initial calls                                                     */
/* ---------------------------------------------------------------- */
static uint64_t sys_getpid(uint64_t a1, uint64_t a2, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    return process_current()->pid;
}

static uint64_t sys_exit(uint64_t status, uint64_t a2, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    if (thread_is_main()) {
        return (uint64_t)ZX_ERR(ZX_EPERM); /* never kill the shell thread */
    }
    process_t *p = process_current();
    if (p != process_kernel()) {
        process_record_exit(p, status);
    }
    g_last_exit_status = status;
    g_exit_count++;
    thread_exit();
}

static uint64_t sys_write(uint64_t fd, uint64_t buf, uint64_t len,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a4; (void)a5; (void)a6;
    if (fd != 1) {
        return (uint64_t)ZX_ERR(ZX_EBADF);
    }
    if (len == 0) {
        return 0;
    }
    if (len > 4096) {
        return (uint64_t)ZX_ERR(ZX_EINVAL);
    }

    char kbuf[128];
    uint64_t done = 0;
    while (done < len) {
        size_t chunk = (size_t)(len - done);
        if (chunk > sizeof(kbuf)) {
            chunk = sizeof(kbuf);
        }
        if (!copy_from_user(kbuf, buf + done, chunk)) {
            return done != 0 ? done : (uint64_t)ZX_ERR(ZX_EFAULT);
        }
        for (size_t i = 0; i < chunk; i++) {
            con_putc(kbuf[i]);
        }
        done += chunk;
    }
    return done;
}

static uint64_t sys_info(uint64_t field, uint64_t a2, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    mem_stats_t m;
    switch (field) {
    case SYSINFO_ABI_VERSION:
        return ZX_SYSCALL_ABI_VERSION;
    case SYSINFO_KERNEL_VERSION:
        return (0ull << 32) | (1ull << 16) | 0ull; /* 0.1.0 */
    case SYSINFO_MEM_TOTAL_PAGES:
        pmm_stats(&m);
        return m.managed_pages;
    case SYSINFO_MEM_FREE_PAGES:
        pmm_stats(&m);
        return m.free_pages;
    case SYSINFO_CPU_COUNT:
        return 1; /* only the BSP executes; see docs/smp.md */
    case SYSINFO_TICK_HZ:
        return TIMER_HZ;
    case SYSINFO_UPTIME_TICKS:
        return timer_ticks();
    case SYSINFO_PAGE_SIZE:
        return PAGE_SIZE;
    default:
        return (uint64_t)ZX_ERR(ZX_EINVAL);
    }
}

static uint64_t sys_yield(uint64_t a1, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    thread_yield();
    return 0;
}

static uint64_t sys_sleep(uint64_t ticks, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    if (ticks == 0 || ticks > 360000) { /* at most one hour */
        return (uint64_t)ZX_ERR(ZX_EINVAL);
    }
    thread_sleep(ticks);
    return 0;
}

uint64_t syscall_dispatch(uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    if (nr >= 256 || g_syscalls[nr].fn == NULL) {
        return (uint64_t)ZX_ERR(ZX_ENOSYS);
    }
    return g_syscalls[nr].fn(a1, a2, a3, a4, a5, a6);
}

void syscall_init(void)
{
    memset(g_syscalls, 0, sizeof(g_syscalls));
    g_last_exit_status = 0;
    g_exit_count = 0;
    g_syscall_saved_rsp = 0;

    /* EFER.SCE enables SYSCALL/SYSRET. */
    const uint32_t msr_efer = 0xC0000080u;
    wrmsr(msr_efer, rdmsr(msr_efer) | 1u);

    /* STAR: SYSCALL CS/SS from bits 47:32, SYSRET base from bits 63:48.
     * SYSRET loads CS = base + 16 and SS = base + 8, so the base must be
     * 0x10 to land on user code 0x20 and user data 0x18. */
    wrmsr(0xC0000081u, ((uint64_t)0x10 << 48) | ((uint64_t)0x08 << 32));
    wrmsr(0xC0000082u, (uint64_t)(uintptr_t)syscall_entry); /* LSTAR */
    /* FMASK: clear IF, TF, DF, NT and AC on entry. */
    wrmsr(0xC0000084u, 0x200u | 0x100u | 0x400u | 0x4000u | 0x40000u);

    syscall_register(SYS_GETPID, "getpid", sys_getpid);
    syscall_register(SYS_EXIT,   "exit",   sys_exit);
    syscall_register(SYS_WRITE,  "write",  sys_write);
    syscall_register(SYS_INFO,   "info",   sys_info);
    syscall_register(SYS_YIELD,  "yield",  sys_yield);
    syscall_register(SYS_SLEEP,  "sleep",  sys_sleep);
}
