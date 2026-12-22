#pragma once
/*
 * ZenoxOS user-space system-call ABI (ZX ABI v1).
 *
 * Mirrors the kernel's src/syscall.h. Applications use these wrappers only;
 * no kernel-internal structure is exposed.
 *
 * Calling convention: RAX = number, RDI/RSI/RDX/R10/R8/R9 = arguments.
 * Return: RAX >= 0 result, or a negative error code (-ZX_E...).
 * Preserved: RBX, RBP, R12-R15. Clobbered: RAX, RCX, R11 and the argument
 * registers (the kernel does not preserve them).
 */

typedef unsigned char zx_u8;
typedef signed char zx_i8;
typedef unsigned short zx_u16;
typedef signed short zx_i16;
typedef unsigned long zx_u64;
typedef long zx_i64;
typedef unsigned int zx_u32;
typedef signed int zx_i32;

#define ZX_SYS_GETPID    0
#define ZX_SYS_EXIT      1
#define ZX_SYS_WRITE     2
#define ZX_SYS_INFO      3
#define ZX_SYS_YIELD     4
#define ZX_SYS_SLEEP     5
#define ZX_SYS_OPEN      6
#define ZX_SYS_READ      7
#define ZX_SYS_CLOSE     8
#define ZX_SYS_STAT      9
#define ZX_SYS_SEEK      10
#define ZX_SYS_GETDENTS  11
#define ZX_SYS_MKDIR     12
#define ZX_SYS_UNLINK    13
#define ZX_SYS_RMDIR     14
#define ZX_SYS_RENAME    15
#define ZX_SYS_TRUNCATE  16
#define ZX_SYS_WAIT      17
#define ZX_SYS_SPAWN     18
#define ZX_SYS_PROCLIST  19
#define ZX_SYS_PIPE      20
#define ZX_SYS_DUP2      21
#define ZX_SYS_INPUT     22
#define ZX_SYS_SHM       23
#define ZX_SYS_DISPLAY   24

/* Shared memory (SYS_SHM): mirrored from the kernel, layout asserted. */
#define ZX_SHM_CREATE 0u
#define ZX_SHM_MAP    1u
#define ZX_SHM_UNMAP  2u
#define ZX_SHM_INFO   3u

typedef struct {
    zx_u64 handle;
    zx_u64 address;
    zx_u64 size;
    zx_u64 refs;
} zx_shm_result_t;

/* Display output (SYS_DISPLAY). */
#define ZX_DISPLAY_INFO    0u
#define ZX_DISPLAY_ACQUIRE 1u
#define ZX_DISPLAY_RELEASE 2u
#define ZX_DISPLAY_PRESENT 3u

typedef struct {
    zx_u32 width;
    zx_u32 height;
    zx_u32 pitch;
    zx_u32 bpp;
    zx_u32 format;
    zx_u32 red_mask;
    zx_u32 green_mask;
    zx_u32 blue_mask;
    zx_u32 owned;
} zx_display_info_t;

typedef struct {
    zx_u64 address;
    zx_i32 x;
    zx_i32 y;
    zx_i32 w;
    zx_i32 h;
    zx_u32 pitch;
    zx_u32 format;
} zx_display_blit_t;

_Static_assert(sizeof(zx_shm_result_t) == 32, "shm ABI");
_Static_assert(sizeof(zx_display_info_t) == 36, "display info ABI");
_Static_assert(sizeof(zx_display_blit_t) == 32, "display blit ABI");

/* Unified input events (layout identical to the kernel's input_event_t). */
#define ZX_INPUT_KEY     1u
#define ZX_INPUT_POINTER 2u
#define ZX_INPUT_BUTTON  3u

#define ZX_BTN_LEFT   1u
#define ZX_BTN_RIGHT  2u
#define ZX_BTN_MIDDLE 4u

typedef struct {
    zx_u32 type;
    zx_u32 code;
    zx_i32 value;
    zx_i32 x;
    zx_i32 y;
    zx_i32 dx;
    zx_i32 dy;
    zx_u32 buttons;
    zx_u32 ticks;
} zx_input_event_t;

_Static_assert(sizeof(zx_input_event_t) == 36, "input event ABI");

#define ZX_EAGAIN     11
#define ZX_EPERM      1
#define ZX_READ_NONBLOCK 1u
#define ZX_ENOENT     2
#define ZX_EIO        5
#define ZX_ENOEXEC    8
#define ZX_EBADF      9
#define ZX_ECHILD     10
#define ZX_ENOMEM     12
#define ZX_EBUSY      16
#define ZX_EEXIST     17
#define ZX_EXDEV      18
#define ZX_ENOTDIR    20
#define ZX_EINVAL     22
#define ZX_EMFILE     24
#define ZX_ENOSPC     28
#define ZX_ENOSYS     38
#define ZX_ENOTEMPTY  39
#define ZX_EPIPE      32
#define ZX_EFAULT     14

#define ZX_O_RDONLY 0u
#define ZX_O_WRONLY 1u
#define ZX_O_RDWR   2u
#define ZX_O_CREAT  0x40u
#define ZX_O_TRUNC  0x200u

#define ZX_SEEK_SET 0
#define ZX_SEEK_CUR 1
#define ZX_SEEK_END 2

#define ZX_STDIN  0
#define ZX_STDOUT 1
#define ZX_STDERR 2

#define ZX_INFO_ABI_VERSION     0
#define ZX_INFO_KERNEL_VERSION  1
#define ZX_INFO_MEM_TOTAL_PAGES 2
#define ZX_INFO_MEM_FREE_PAGES  3
#define ZX_INFO_CPU_COUNT       4
#define ZX_INFO_TICK_HZ         5
#define ZX_INFO_UPTIME_TICKS    6
#define ZX_INFO_PAGE_SIZE       7

/* Process list entry (matches the kernel's zx_procinfo_t). */
typedef struct {
    zx_u32 pid;
    zx_u32 parent;
    zx_u32 state;
    char   name[16];
} zx_procinfo_t;

#define ZX_MODE_DIR  0x4000u
#define ZX_MODE_FILE 0x8000u

/* Userspace metadata structures (stable ABI, 24 and 72 bytes). */
typedef struct {
    zx_u64 size;
    zx_u64 ino;
    zx_u32 mode;
    zx_u32 pad;
} zx_stat_t;

typedef struct {
    zx_u64 ino;
    zx_u32 mode;
    zx_u32 name_len;
    char   name[56];
} zx_dirent_t;

/* Raw system call; prefer the typed wrappers below. */
long zx_syscall(long nr, long a1, long a2, long a3, long a4, long a5, long a6);

long zx_getpid(void);
__attribute__((noreturn)) void zx_exit(int status);
long zx_write(int fd, const void *buf, zx_u64 len);
long zx_read(int fd, void *buf, zx_u64 len);
long zx_read_flags(int fd, void *buf, zx_u64 len, zx_u32 flags);
long zx_open(const char *path, zx_u32 flags);
long zx_close(int fd);
long zx_stat(const char *path, zx_stat_t *st);
long zx_seek(int fd, zx_i64 offset, int whence);
long zx_getdents(int fd, zx_dirent_t *buf, zx_u64 len);
long zx_yield(void);
long zx_sleep(zx_u64 ticks);
long zx_wait(long pid, zx_u64 *status);
long zx_mkdir(const char *path);
long zx_unlink(const char *path);
long zx_rmdir(const char *path);
long zx_rename(const char *old_path, const char *new_path);
long zx_truncate(const char *path, zx_u64 size);
long zx_spawn(const char *path, char *const argv[], char *const envp[]);
/* Explicit stdin/stdout descriptors (-1 keeps the console). */
long zx_spawn_stdio(const char *path, char *const argv[], char *const envp[],
                    int in_fd, int out_fd);
long zx_pipe(int fds[2]);
long zx_dup2(int oldfd, int newfd);
long zx_proclist(zx_procinfo_t *buf, zx_u64 max);
long zx_info(zx_u64 field);
long zx_input_read(zx_input_event_t *buf, zx_u64 max);
long zx_shm(zx_u64 op, zx_u64 arg, zx_shm_result_t *out);
long zx_display(zx_u64 op, zx_display_info_t *out);
long zx_display_present(const zx_display_blit_t *blit);
