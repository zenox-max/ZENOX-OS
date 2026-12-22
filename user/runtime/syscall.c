#include "zx.h"
#include "zxlib.h"

/*
 * Thin, validated wrappers over the ZX system-call ABI. The raw call declares
 * every argument register as read-write so the compiler knows they are
 * clobbered (the kernel does not preserve them).
 */

long zx_syscall(long nr, long a1, long a2, long a3, long a4, long a5, long a6)
{
    register long r10 __asm__("r10") = a4;
    register long r8 __asm__("r8") = a5;
    register long r9 __asm__("r9") = a6;
    long ret;
    __asm__ volatile("syscall"
                     : "=a"(ret), "+D"(a1), "+S"(a2), "+d"(a3), "+r"(r10), "+r"(r8), "+r"(r9)
                     : "0"(nr)
                     : "rcx", "r11", "memory");
    return ret;
}

long zx_getpid(void)
{
    return zx_syscall(ZX_SYS_GETPID, 0, 0, 0, 0, 0, 0);
}

void zx_exit(int status)
{
    (void)zx_syscall(ZX_SYS_EXIT, status, 0, 0, 0, 0, 0);
    for (;;) {
    }
}

long zx_write(int fd, const void *buf, zx_u64 len)
{
    if (fd < 0 || (buf == 0 && len != 0)) {
        return -ZX_EINVAL;
    }
    return zx_syscall(ZX_SYS_WRITE, fd, (long)(zx_u64)buf, (long)len, 0, 0, 0);
}

long zx_read_flags(int fd, void *buf, zx_u64 len, zx_u32 flags)
{
    if (fd < 0 || buf == 0) {
        return -ZX_EINVAL;
    }
    return zx_syscall(ZX_SYS_READ, fd, (long)(zx_u64)buf, (long)len, (long)flags, 0, 0);
}

long zx_read(int fd, void *buf, zx_u64 len)
{
    return zx_read_flags(fd, buf, len, 0);
}

long zx_open(const char *path, zx_u32 flags)
{
    if (path == 0) {
        return -ZX_EINVAL;
    }
    return zx_syscall(ZX_SYS_OPEN, (long)(zx_u64)path, (long)flags, 0, 0, 0, 0);
}

long zx_close(int fd)
{
    if (fd < 0) {
        return -ZX_EBADF;
    }
    return zx_syscall(ZX_SYS_CLOSE, fd, 0, 0, 0, 0, 0);
}

long zx_stat(const char *path, zx_stat_t *st)
{
    if (path == 0 || st == 0) {
        return -ZX_EINVAL;
    }
    return zx_syscall(ZX_SYS_STAT, (long)(zx_u64)path, (long)(zx_u64)st, 0, 0, 0, 0);
}

long zx_seek(int fd, zx_i64 offset, int whence)
{
    if (fd < 0 || whence < 0 || whence > 2) {
        return -ZX_EINVAL;
    }
    return zx_syscall(ZX_SYS_SEEK, fd, offset, whence, 0, 0, 0);
}

long zx_getdents(int fd, zx_dirent_t *buf, zx_u64 len)
{
    if (fd < 0 || buf == 0 || len < sizeof(zx_dirent_t)) {
        return -ZX_EINVAL;
    }
    return zx_syscall(ZX_SYS_GETDENTS, fd, (long)(zx_u64)buf, (long)len, 0, 0, 0);
}

long zx_yield(void)
{
    return zx_syscall(ZX_SYS_YIELD, 0, 0, 0, 0, 0, 0);
}

long zx_sleep(zx_u64 ticks)
{
    if (ticks == 0) {
        return -ZX_EINVAL;
    }
    return zx_syscall(ZX_SYS_SLEEP, (long)ticks, 0, 0, 0, 0, 0);
}

long zx_wait(long pid, zx_u64 *status)
{
    return zx_syscall(ZX_SYS_WAIT, pid, (long)(zx_u64)status, 0, 0, 0, 0);
}

long zx_mkdir(const char *path)
{
    if (path == 0) {
        return -ZX_EINVAL;
    }
    return zx_syscall(ZX_SYS_MKDIR, (long)(zx_u64)path, ZX_MODE_DIR, 0, 0, 0, 0);
}

long zx_unlink(const char *path)
{
    if (path == 0) {
        return -ZX_EINVAL;
    }
    return zx_syscall(ZX_SYS_UNLINK, (long)(zx_u64)path, 0, 0, 0, 0, 0);
}

long zx_rmdir(const char *path)
{
    if (path == 0) {
        return -ZX_EINVAL;
    }
    return zx_syscall(ZX_SYS_RMDIR, (long)(zx_u64)path, 0, 0, 0, 0, 0);
}

long zx_rename(const char *old_path, const char *new_path)
{
    if (old_path == 0 || new_path == 0) {
        return -ZX_EINVAL;
    }
    return zx_syscall(ZX_SYS_RENAME, (long)(zx_u64)old_path, (long)(zx_u64)new_path, 0, 0, 0, 0);
}

long zx_spawn_stdio(const char *path, char *const argv[], char *const envp[],
                    int in_fd, int out_fd)
{
    if (path == 0) {
        return -ZX_EINVAL;
    }
    return zx_syscall(ZX_SYS_SPAWN, (long)(zx_u64)path, (long)(zx_u64)argv,
                      (long)(zx_u64)envp, (long)(zx_i64)in_fd, (long)(zx_i64)out_fd, 0);
}

long zx_spawn(const char *path, char *const argv[], char *const envp[])
{
    return zx_spawn_stdio(path, argv, envp, -1, -1);
}

long zx_pipe(int fds[2])
{
    if (fds == 0) {
        return -ZX_EINVAL;
    }
    return zx_syscall(ZX_SYS_PIPE, (long)(zx_u64)fds, 0, 0, 0, 0, 0);
}

long zx_dup2(int oldfd, int newfd)
{
    if (oldfd < 0 || newfd < 0) {
        return -ZX_EBADF;
    }
    return zx_syscall(ZX_SYS_DUP2, oldfd, newfd, 0, 0, 0, 0);
}

long zx_proclist(zx_procinfo_t *buf, zx_u64 max)
{
    if (buf == 0 || max == 0) {
        return -ZX_EINVAL;
    }
    return zx_syscall(ZX_SYS_PROCLIST, (long)(zx_u64)buf, (long)max, 0, 0, 0, 0);
}

long zx_input_read(zx_input_event_t *buf, zx_u64 max)
{
    if (buf == 0 || max == 0) {
        return -ZX_EINVAL;
    }
    return zx_syscall(ZX_SYS_INPUT, (long)(zx_u64)buf, (long)max, 0, 0, 0, 0);
}

long zx_shm(zx_u64 op, zx_u64 arg, zx_shm_result_t *out)
{
    return zx_syscall(ZX_SYS_SHM, (long)op, (long)arg, (long)(zx_u64)out, 0, 0, 0);
}

long zx_display(zx_u64 op, zx_display_info_t *out)
{
    return zx_syscall(ZX_SYS_DISPLAY, (long)op, (long)(zx_u64)out, 0, 0, 0, 0);
}

long zx_display_present(const zx_display_blit_t *blit)
{
    if (blit == 0) {
        return -ZX_EINVAL;
    }
    return zx_syscall(ZX_SYS_DISPLAY, ZX_DISPLAY_PRESENT, 0, (long)(zx_u64)blit, 0, 0, 0);
}

long zx_info(zx_u64 field)
{
    return zx_syscall(ZX_SYS_INFO, (long)field, 0, 0, 0, 0, 0);
}

long zx_truncate(const char *path, zx_u64 size)
{
    if (path == 0) {
        return -ZX_EINVAL;
    }
    return zx_syscall(ZX_SYS_TRUNCATE, (long)(zx_u64)path, (long)size, 0, 0, 0, 0);
}
