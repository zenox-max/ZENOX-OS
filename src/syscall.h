#pragma once
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * ZENOX system-call ABI, version 1.
 *
 * Invocation: the SYSCALL instruction.
 *   RAX                      call number
 *   RDI, RSI, RDX, R10, R8, R9  arguments 1..6
 * Return:
 *   RAX = result (>= 0) or a negative error code, ZX_ERR(errno)
 *
 * Preserved: RBX, RBP, R12, R13, R14, R15.
 * Clobbered: RAX (return), RCX and R11 (by SYSCALL itself), RDI, RSI, RDX,
 *            R8, R9, R10 (scratch).
 *
 * The kernel enters with interrupts masked (FMASK) and may sleep or yield
 * inside a call. Call numbers are stable and are never reused; new calls get
 * new numbers. SYS_INFO reports the ABI version.
 */

#define ZX_SYSCALL_ABI_VERSION 1u

#define ZX_EAGAIN   11
#define ZX_EPERM     1
#define ZX_READ_NONBLOCK 1u /* SYS_READ flag: return EAGAIN instead of blocking */
#define ZX_ENOENT    2
#define ZX_EIO       5
#define ZX_EBADF     9
#define ZX_ECHILD   10
#define ZX_ENOMEM   12
#define ZX_EBUSY    16
#define ZX_EEXIST   17
#define ZX_ENOEXEC   8
#define ZX_EXDEV    18
#define ZX_ENOTDIR  20
#define ZX_EMFILE   24
#define ZX_ENOSPC   28
#define ZX_ENOTEMPTY 39
#define ZX_EPIPE    32
#define ZX_ENODEV   19
#define ZX_EBADF     9
#define ZX_ECHILD   10
#define ZX_EFAULT   14
#define ZX_EINVAL   22
#define ZX_ENOSYS   38
#define ZX_EOVERFLOW 75

#define ZX_ERR(n) (-(int64_t)(n))

typedef uint64_t (*syscall_fn_t)(uint64_t a1, uint64_t a2, uint64_t a3,
                                 uint64_t a4, uint64_t a5, uint64_t a6);

enum {
    SYS_GETPID = 0,
    SYS_EXIT   = 1,
    SYS_WRITE  = 2,
    SYS_INFO   = 3,
    SYS_YIELD  = 4,
    SYS_SLEEP  = 5,
    SYS_OPEN   = 6,
    SYS_READ   = 7,
    SYS_CLOSE  = 8,
    SYS_STAT   = 9,
    SYS_SEEK   = 10,
    SYS_GETDENTS = 11,
    SYS_MKDIR  = 12,
    SYS_UNLINK = 13,
    SYS_RMDIR  = 14,
    SYS_RENAME = 15,
    SYS_TRUNCATE = 16,
    SYS_WAIT   = 17,
    SYS_SPAWN  = 18,
    SYS_PROCLIST = 19,
    SYS_PIPE   = 20,
    SYS_DUP2   = 21,
    SYS_INPUT  = 22,
    SYS_SHM    = 23,
    SYS_DISPLAY = 24,
    SYS_COUNT  = 25
};

/* Userspace-visible metadata structures (stable ABI). */
typedef struct {
    uint64_t size;
    uint64_t ino;
    uint32_t mode;
    uint32_t pad;
} zx_stat_t;

typedef struct {
    uint64_t ino;
    uint32_t mode;
    uint32_t name_len;
    char     name[56];
} zx_dirent_t;

/* Shared-memory operations (SYS_SHM). */
#define ZX_SHM_CREATE 0u
#define ZX_SHM_MAP    1u
#define ZX_SHM_UNMAP  2u
#define ZX_SHM_INFO   3u

/* Mirrored in user/zx.h; sizes are asserted on both sides. */
typedef struct {
    uint64_t handle;
    uint64_t address;
    uint64_t size;
    uint64_t refs;
} zx_shm_result_t;

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t bpp;
    uint32_t format;
    uint32_t red_mask;
    uint32_t green_mask;
    uint32_t blue_mask;
    uint32_t owned;
} zx_display_info_t;

typedef struct {
    uint64_t address;
    int32_t  x;
    int32_t  y;
    int32_t  w;
    int32_t  h;
    uint32_t pitch;
    uint32_t format;
} zx_display_blit_t;

/* Display operations (SYS_DISPLAY). */
#define ZX_DISPLAY_INFO    0u
#define ZX_DISPLAY_ACQUIRE 1u
#define ZX_DISPLAY_RELEASE 2u
#define ZX_DISPLAY_PRESENT 3u

/* Process list entry (SYS_PROCLIST); name is PROCESS_NAME_MAX = 16 bytes. */
typedef struct {
    uint32_t pid;
    uint32_t parent;
    uint32_t state;
    char     name[16];
} zx_procinfo_t;

enum {
    SYSINFO_ABI_VERSION = 0,
    SYSINFO_KERNEL_VERSION = 1,
    SYSINFO_MEM_TOTAL_PAGES = 2,
    SYSINFO_MEM_FREE_PAGES = 3,
    SYSINFO_CPU_COUNT = 4,
    SYSINFO_TICK_HZ = 5,
    SYSINFO_UPTIME_TICKS = 6,
    SYSINFO_PAGE_SIZE = 7
};

void        syscall_init(void);
uint64_t    syscall_dispatch(uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3,
                             uint64_t a4, uint64_t a5, uint64_t a6);
int         syscall_register(uint64_t nr, const char *name, syscall_fn_t fn);
const char *syscall_name(uint64_t nr);
uint64_t    syscall_last_exit_status(void);
uint64_t    syscall_exit_count(void);

/* True when a SYSRET to rip with rsp is safe (both inside the user window).
 * The assembly return path enforces the same predicate. */
bool        syscall_return_is_safe(uint64_t rip, uint64_t rsp);

/* Test helper (src/arch/syscall.asm): performs a real SYSCALL and reports
 * which callee-saved registers were clobbered. */
uint64_t    syscall_invoke(uint64_t nr, uint64_t a1, uint64_t a2, uint64_t a3,
                           uint64_t *clobbered_mask);

#ifdef __cplusplus
}
#endif
