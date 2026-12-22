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
#include "vfs.h"
#include "fd.h"
#include "console_input.h"
#include "pipe.h"
#include "input.h"
#include "shm.h"
#include "display.h"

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
        process_mark_exited(p, status);
    }
    g_last_exit_status = status;
    g_exit_count++;
    thread_exit();
}

static uint64_t zx_error(int vfs_err)
{
    switch (vfs_err) {
    case VFS_OK:        return 0;
    case VFS_ENOENT:    return (uint64_t)ZX_ERR(ZX_ENOENT);
    case VFS_ENOTDIR:   return (uint64_t)ZX_ERR(ZX_ENOTDIR);
    case VFS_EMFILE:    return (uint64_t)ZX_ERR(ZX_EMFILE);
    case VFS_EINVAL:    return (uint64_t)ZX_ERR(ZX_EINVAL);
    case VFS_EIO:       return (uint64_t)ZX_ERR(ZX_EIO);
    case VFS_ENOMEM:    return (uint64_t)ZX_ERR(ZX_ENOMEM);
    case VFS_EBUSY:     return (uint64_t)ZX_ERR(ZX_EBUSY);
    case VFS_ENOSPC:    return (uint64_t)ZX_ERR(ZX_ENOSPC);
    case VFS_EFAULT:    return (uint64_t)ZX_ERR(ZX_EFAULT);
    case VFS_ECHILD:    return (uint64_t)ZX_ERR(ZX_ECHILD);
    case VFS_EEXIST:    return (uint64_t)ZX_ERR(ZX_EEXIST);
    case VFS_EXDEV:     return (uint64_t)ZX_ERR(ZX_EXDEV);
    case VFS_ENOEXEC:   return (uint64_t)ZX_ERR(ZX_ENOEXEC);
    case VFS_ENOTEMPTY: return (uint64_t)ZX_ERR(ZX_ENOTEMPTY);
    default:            return (uint64_t)ZX_ERR(ZX_ENOSYS);
    }
}

static uint64_t sys_write(uint64_t fd, uint64_t buf, uint64_t len,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a4; (void)a5; (void)a6;
    if (len > 4096) {
        return (uint64_t)ZX_ERR(ZX_EINVAL);
    }
    process_t *p = process_current();
    fd_entry_t *e = fd_entry(&p->fds, (uint32_t)fd);
    if (e == NULL || e->kind == FD_KIND_FREE) {
        return (uint64_t)ZX_ERR(ZX_EBADF);
    }
    if (len == 0) {
        return 0;
    }

    char kbuf[256];
    uint64_t done = 0;
    while (done < len) {
        size_t chunk = (size_t)(len - done);
        if (chunk > sizeof(kbuf)) chunk = sizeof(kbuf);
        if (!copy_from_user(kbuf, buf + done, chunk)) {
            return done != 0 ? done : (uint64_t)ZX_ERR(ZX_EFAULT);
        }
        if (e->kind == FD_KIND_CONSOLE) {
            for (size_t i = 0; i < chunk; i++) {
                con_putc(kbuf[i]);
            }
            done += chunk;
            continue;
        }
        if (e->kind == FD_KIND_PIPE_W) {
            uint64_t wrote = 0;
            int rc = pipe_write((pipe_t *)e->object, kbuf, chunk, &wrote);
            done += wrote;
            if (rc != PIPE_OK) {
                return done != 0 ? done : (uint64_t)ZX_ERR(ZX_EPIPE);
            }
            continue;
        }
        if (e->kind != FD_KIND_FILE) {
            return done != 0 ? done : (uint64_t)ZX_ERR(ZX_EBADF);
        }
        vfs_file_t *f = (vfs_file_t *)e->object;
        size_t wrote = 0;
        int rc = vfs_write(f, kbuf, chunk, &wrote);
        done += wrote;
        if (rc != VFS_OK) {
            return done != 0 ? done : zx_error(rc);
        }
        if (wrote < chunk) {
            break;
        }
    }
    return done;
}

static int copy_user_string(uint64_t ptr, char *dst, size_t cap)
{
    if (ptr == 0) {
        return VFS_EFAULT;
    }
    for (size_t i = 0; i < cap; i++) {
        if (!copy_from_user(&dst[i], ptr + i, 1)) {
            return VFS_EFAULT;
        }
        if (dst[i] == 0) {
            return VFS_OK;
        }
    }
    return VFS_EINVAL;
}

static uint64_t sys_open(uint64_t path, uint64_t flags, uint64_t mode,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)mode; (void)a4; (void)a5; (void)a6;
    char kpath[VFS_PATH_MAX];
    int rc = copy_user_string(path, kpath, sizeof(kpath));
    if (rc != VFS_OK) {
        return zx_error(rc);
    }
    vfs_file_t *file = NULL;
    rc = vfs_open_flags(kpath, (uint32_t)flags, &file);
    if (rc != VFS_OK) {
        return zx_error(rc);
    }
    int fd = fd_alloc(&process_current()->fds, file);
    if (fd < 0) {
        vfs_close(file);
        return zx_error(fd);
    }
    vfs_close(file); /* the descriptor owns its own reference now */
    return (uint64_t)fd;
}

static uint64_t sys_read(uint64_t fd, uint64_t buf, uint64_t len,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a4; (void)a5; (void)a6;
    if (fd >= FD_MAX) {
        return (uint64_t)ZX_ERR(ZX_EBADF);
    }
    process_t *p = process_current();
    fd_entry_t *e = fd_entry(&p->fds, (uint32_t)fd);
    if (e == NULL || e->kind == FD_KIND_FREE) {
        return (uint64_t)ZX_ERR(ZX_EBADF);
    }
    if (len == 0) {
        return 0;
    }
    char kbuf[256];
    if (e->kind == FD_KIND_CONSOLE) {
        if (buf == 0) {
            return (uint64_t)ZX_ERR(ZX_EINVAL);
        }
        if (len > sizeof(kbuf)) {
            len = sizeof(kbuf);
        }
        if (!user_range_valid(buf, 1, true)) {
            return (uint64_t)ZX_ERR(ZX_EFAULT);
        }
        int n = console_input_read(kbuf, (size_t)len);
        if (n <= 0) {
            return 0;
        }
        if (!copy_to_user(buf, kbuf, (size_t)n)) {
            return (uint64_t)ZX_ERR(ZX_EFAULT);
        }
        return (uint64_t)n;
    }
    if (e->kind == FD_KIND_PIPE_R) {
        if (!user_range_valid(buf, 1, true)) {
            return (uint64_t)ZX_ERR(ZX_EFAULT);
        }
        uint64_t got = 0;
        size_t chunk = len > sizeof(kbuf) ? sizeof(kbuf) : (size_t)len;
        int rc = pipe_read((pipe_t *)e->object, kbuf, chunk, &got, (a4 & ZX_READ_NONBLOCK) != 0);
        if (rc == PIPE_EAGAIN) {
            return (uint64_t)ZX_ERR(ZX_EAGAIN);
        }
        if (rc != PIPE_OK) {
            return (uint64_t)ZX_ERR(ZX_EIO);
        }
        if (got == 0) {
            return 0; /* EOF: every writer is gone */
        }
        if (!copy_to_user(buf, kbuf, got)) {
            return (uint64_t)ZX_ERR(ZX_EFAULT);
        }
        return got;
    }
    if (e->kind != FD_KIND_FILE) {
        return (uint64_t)ZX_ERR(ZX_EBADF);
    }
    vfs_file_t *f = (vfs_file_t *)e->object;
    if (len > 4096) {
        len = 4096;
    }
    uint64_t total = 0;
    while (total < len) {
        size_t chunk = (size_t)(len - total);
        if (chunk > sizeof(kbuf)) chunk = sizeof(kbuf);
        size_t got = 0;
        int rc = vfs_read(f, kbuf, chunk, &got);
        if (rc != VFS_OK) {
            return total != 0 ? total : zx_error(rc);
        }
        if (got == 0) {
            break;
        }
        if (!copy_to_user(buf + total, kbuf, got)) {
            return total != 0 ? total : (uint64_t)ZX_ERR(ZX_EFAULT);
        }
        total += got;
        if (got < chunk) {
            break;
        }
    }
    return total;
}

static uint64_t sys_close(uint64_t fd, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    if (fd >= FD_MAX) {
        return (uint64_t)ZX_ERR(ZX_EBADF); /* never truncate a wide fd */
    }
    int rc = fd_close(&process_current()->fds, (uint32_t)fd);
    if (rc == VFS_EINVAL) {
        return (uint64_t)ZX_ERR(ZX_EBADF); /* invalid or already closed */
    }
    return zx_error(rc);
}

static uint64_t sys_stat(uint64_t path, uint64_t stptr, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a3; (void)a4; (void)a5; (void)a6;
    char kpath[VFS_PATH_MAX];
    int rc = copy_user_string(path, kpath, sizeof(kpath));
    if (rc != VFS_OK) {
        return zx_error(rc);
    }
    vfs_stat_t st;
    rc = vfs_stat(kpath, &st);
    if (rc != VFS_OK) {
        return zx_error(rc);
    }
    zx_stat_t out;
    memset(&out, 0, sizeof(out));
    out.size = st.size;
    out.ino = st.ino;
    out.mode = st.mode;
    if (!copy_to_user(stptr, &out, sizeof(out))) {
        return (uint64_t)ZX_ERR(ZX_EFAULT);
    }
    return 0;
}

static uint64_t sys_seek(uint64_t fd, uint64_t offset, uint64_t whence,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a4; (void)a5; (void)a6;
    if (fd >= FD_MAX) {
        return (uint64_t)ZX_ERR(ZX_EBADF);
    }
    vfs_file_t *f = fd_get(&process_current()->fds, (uint32_t)fd);
    if (f == NULL) {
        return (uint64_t)ZX_ERR(ZX_EBADF);
    }
    uint64_t base;
    switch (whence) {
    case 0: base = 0; break;
    case 1: base = f->pos; break;
    case 2: base = f->dentry->inode->size; break;
    default: return (uint64_t)ZX_ERR(ZX_EINVAL);
    }
    int64_t target;
    if (__builtin_add_overflow((int64_t)base, (int64_t)offset, &target) ||
        target < 0 || (uint64_t)target > f->dentry->inode->size) {
        return (uint64_t)ZX_ERR(ZX_EINVAL);
    }
    int rc = vfs_seek(f, (uint64_t)target);
    return rc == VFS_OK ? (uint64_t)target : zx_error(rc);
}

static uint64_t sys_unlink(uint64_t path, uint64_t a2, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    char kpath[VFS_PATH_MAX];
    int rc = copy_user_string(path, kpath, sizeof(kpath));
    if (rc != VFS_OK) {
        return zx_error(rc);
    }
    return zx_error(vfs_unlink(kpath));
}

static uint64_t sys_rmdir(uint64_t path, uint64_t a2, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    char kpath[VFS_PATH_MAX];
    int rc = copy_user_string(path, kpath, sizeof(kpath));
    if (rc != VFS_OK) {
        return zx_error(rc);
    }
    return zx_error(vfs_rmdir(kpath));
}

static uint64_t sys_rename(uint64_t src, uint64_t dst, uint64_t a3,
                           uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a3; (void)a4; (void)a5; (void)a6;
    char ksrc[VFS_PATH_MAX];
    char kdst[VFS_PATH_MAX];
    int rc = copy_user_string(src, ksrc, sizeof(ksrc));
    if (rc != VFS_OK) {
        return zx_error(rc);
    }
    rc = copy_user_string(dst, kdst, sizeof(kdst));
    if (rc != VFS_OK) {
        return zx_error(rc);
    }
    return zx_error(vfs_rename(ksrc, kdst));
}

static uint64_t sys_truncate(uint64_t path, uint64_t size, uint64_t a3,
                             uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a3; (void)a4; (void)a5; (void)a6;
    char kpath[VFS_PATH_MAX];
    int rc = copy_user_string(path, kpath, sizeof(kpath));
    if (rc != VFS_OK) {
        return zx_error(rc);
    }
    return zx_error(vfs_truncate(kpath, size));
}

static uint64_t sys_spawn(uint64_t path, uint64_t uargv, uint64_t uenvp,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a6;
    process_t *self = process_current();
    int in_fd = -1;
    int out_fd = -1;
    if (a4 != ~0ull) {
        fd_entry_t *fe = fd_entry(&self->fds, (uint32_t)a4);
        if (a4 >= FD_MAX || fe == NULL || fe->kind == FD_KIND_FREE) {
            return (uint64_t)ZX_ERR(ZX_EBADF);
        }
        in_fd = (int)a4;
    }
    if (a5 != ~0ull) {
        fd_entry_t *fe = fd_entry(&self->fds, (uint32_t)a5);
        if (a5 >= FD_MAX || fe == NULL || fe->kind == FD_KIND_FREE) {
            return (uint64_t)ZX_ERR(ZX_EBADF);
        }
        out_fd = (int)a5;
    }
    char kpath[VFS_PATH_MAX];
    int rc = copy_user_string(path, kpath, sizeof(kpath));
    if (rc != VFS_OK) {
        return zx_error(rc);
    }

    /* Flat buffers with explicit offsets: see the arg ABI in docs/syscalls.md. */
    char argbuf[PROCESS_ARG_MAX * PROCESS_ARG_STR_MAX];
    const char *kargv[PROCESS_ARG_MAX];
    uint32_t argc = 0;
    if (uargv != 0) {
        for (; argc < PROCESS_ARG_MAX; argc++) {
            uint64_t ptr = 0;
            if (!copy_from_user(&ptr, uargv + (uint64_t)argc * 8u, 8u)) {
                return (uint64_t)ZX_ERR(ZX_EFAULT);
            }
            if (ptr == 0) {
                break;
            }
            char *slot = argbuf + (uint64_t)argc * PROCESS_ARG_STR_MAX;
            if (copy_user_string(ptr, slot, PROCESS_ARG_STR_MAX) != VFS_OK) {
                return (uint64_t)ZX_ERR(ZX_EFAULT);
            }
            kargv[argc] = slot;
        }
    }
    char envbuf[PROCESS_ENV_MAX * PROCESS_ARG_STR_MAX];
    const char *kenv[PROCESS_ENV_MAX];
    uint32_t envc = 0;
    if (uenvp != 0) {
        for (; envc < PROCESS_ENV_MAX; envc++) {
            uint64_t ptr = 0;
            if (!copy_from_user(&ptr, uenvp + (uint64_t)envc * 8u, 8u)) {
                return (uint64_t)ZX_ERR(ZX_EFAULT);
            }
            if (ptr == 0) {
                break;
            }
            char *slot = envbuf + (uint64_t)envc * PROCESS_ARG_STR_MAX;
            if (copy_user_string(ptr, slot, PROCESS_ARG_STR_MAX) != VFS_OK) {
                return (uint64_t)ZX_ERR(ZX_EFAULT);
            }
            kenv[envc] = slot;
        }
    }

    process_spawn_opts_t opts;
    opts.argc = argc;
    opts.argv = kargv;
    opts.envc = envc;
    opts.envp = kenv;
    opts.stdin_fd = in_fd;
    opts.stdout_fd = out_fd;
    const uint64_t flags = irq_save();
    rc = process_spawn_path_opts(kpath, "child", &opts, NULL);
    const uint32_t pid = process_last_spawn_pid();
    irq_restore(flags);
    if (rc != VFS_OK) {
        return zx_error(rc);
    }
    return pid;
}

static uint64_t shm_error(int rc)
{
    switch (rc) {
    case SHM_EINVAL: return (uint64_t)ZX_ERR(ZX_EINVAL);
    case SHM_ENOMEM: return (uint64_t)ZX_ERR(ZX_ENOMEM);
    case SHM_EBADF:  return (uint64_t)ZX_ERR(ZX_EBADF);
    case SHM_EMFILE: return (uint64_t)ZX_ERR(ZX_EMFILE);
    default:         return (uint64_t)ZX_ERR(ZX_EIO);
    }
}

static uint64_t display_error(int rc)
{
    switch (rc) {
    case DISPLAY_OK:     return 0;
    case DISPLAY_EPERM:  return (uint64_t)ZX_ERR(ZX_EPERM);
    case DISPLAY_EBUSY:  return (uint64_t)ZX_ERR(ZX_EBUSY);
    case DISPLAY_EINVAL: return (uint64_t)ZX_ERR(ZX_EINVAL);
    default:            return (uint64_t)ZX_ERR(ZX_EIO);
    }
}

_Static_assert(sizeof(zx_shm_result_t) == 32, "shm ABI");
_Static_assert(sizeof(zx_display_info_t) == 36, "display info ABI");
_Static_assert(sizeof(zx_display_blit_t) == 32, "display blit ABI");

static uint64_t sys_shm(uint64_t op, uint64_t arg, uint64_t uout,
                       uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a4; (void)a5; (void)a6;
    process_t *p = process_current();
    if (uout != 0 && !user_range_valid(uout, sizeof(zx_shm_result_t), true)) {
        return (uint64_t)ZX_ERR(ZX_EFAULT);
    }
    shm_result_t res;
    memset(&res, 0, sizeof(res));
    int rc;
    switch (op) {
    case ZX_SHM_CREATE: rc = shm_create(arg, p->pml4, p->pid, &res); break;
    case ZX_SHM_MAP:    rc = shm_map(arg, p->pml4, p->pid, &res); break;
    case ZX_SHM_UNMAP:  rc = shm_unmap(arg, p->pml4, p->pid); break;
    case ZX_SHM_INFO:   rc = shm_info(arg, &res); break;
    default:            return (uint64_t)ZX_ERR(ZX_EINVAL);
    }
    if (rc != SHM_OK) {
        return shm_error(rc);
    }
    if (uout != 0) {
        zx_shm_result_t out;
        out.handle = res.handle;
        out.address = res.address;
        out.size = res.size;
        out.refs = res.refs;
        if (!copy_to_user(uout, &out, sizeof(out))) {
            return (uint64_t)ZX_ERR(ZX_EFAULT);
        }
    }
    return res.handle;
}

static uint64_t sys_display(uint64_t op, uint64_t uout, uint64_t arg,
                            uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a4; (void)a5; (void)a6;
    process_t *p = process_current();
    display_info_t info;
    int rc;
    switch (op) {
    case ZX_DISPLAY_INFO:
    case ZX_DISPLAY_ACQUIRE:
        if (uout == 0 || !user_range_valid(uout, sizeof(zx_display_info_t), true)) {
            return (uint64_t)ZX_ERR(ZX_EFAULT);
        }
        rc = op == ZX_DISPLAY_INFO ? display_info(p->pid, &info)
                                  : display_acquire(p->pid, &info);
        if (rc != DISPLAY_OK) {
            return display_error(rc);
        }
        zx_display_info_t out;
        out.width = info.width;
        out.height = info.height;
        out.pitch = info.pitch;
        out.bpp = info.bpp;
        out.format = info.format;
        out.red_mask = info.red_mask;
        out.green_mask = info.green_mask;
        out.blue_mask = info.blue_mask;
        out.owned = info.owned;
        if (!copy_to_user(uout, &out, sizeof(out))) {
            return (uint64_t)ZX_ERR(ZX_EFAULT);
        }
        return 0;
    case ZX_DISPLAY_RELEASE:
        return display_error(display_release(p->pid));
    case ZX_DISPLAY_PRESENT: {
        if (arg == 0) {
            return (uint64_t)ZX_ERR(ZX_EFAULT);
        }
        zx_display_blit_t blit;
        if (!copy_from_user(&blit, arg, sizeof(blit))) {
            return (uint64_t)ZX_ERR(ZX_EFAULT);
        }
        return display_error(display_present(p->pid, blit.address, blit.pitch, blit.format,
                                             blit.x, blit.y, blit.w, blit.h));
    }
    default:
        return (uint64_t)ZX_ERR(ZX_EINVAL);
    }
}

static uint64_t sys_input(uint64_t ubuf, uint64_t max, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a3; (void)a4; (void)a5; (void)a6;
    if (ubuf == 0 || max == 0 || max > 32) {
        return (uint64_t)ZX_ERR(ZX_EINVAL);
    }
    const uint64_t bytes = max * sizeof(input_event_t);
    if (!user_range_valid(ubuf, bytes, true)) {
        return (uint64_t)ZX_ERR(ZX_EFAULT);
    }
    input_event_t events[32];
    uint64_t n = 0;
    while (n < max && input_pop(&events[n])) {
        n++;
    }
    if (n == 0) {
        return 0; /* empty queue: non-blocking by design */
    }
    if (!copy_to_user(ubuf, events, n * sizeof(input_event_t))) {
        return (uint64_t)ZX_ERR(ZX_EFAULT);
    }
    return n;
}

static uint64_t sys_proclist(uint64_t ubuf, uint64_t max, uint64_t a3,
                             uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a3; (void)a4; (void)a5; (void)a6;
    if (max == 0 || max > PROCESS_MAX) {
        max = PROCESS_MAX;
    }
    zx_procinfo_t list[PROCESS_MAX];
    uint32_t n = 0;
    for (uint32_t i = 0; i < PROCESS_MAX; i++) {
        const process_t *p = process_at(i);
        if (p->state == PROCESS_UNUSED) {
            continue;
        }
        list[n].pid = p->pid;
        list[n].parent = p->parent_pid;
        list[n].state = (uint32_t)p->state;
        strncpy(list[n].name, p->name, sizeof(list[n].name) - 1);
        list[n].name[sizeof(list[n].name) - 1] = '\0';
        n++;
    }
    if (n == 0) {
        return 0;
    }
    const uint64_t bytes = (uint64_t)n * sizeof(zx_procinfo_t);
    if (!user_range_valid(ubuf, bytes, true)) {
        return (uint64_t)ZX_ERR(ZX_EFAULT);
    }
    if (!copy_to_user(ubuf, list, (size_t)bytes)) {
        return (uint64_t)ZX_ERR(ZX_EFAULT);
    }
    return n;
}

static uint64_t sys_wait(uint64_t pid, uint64_t status_ptr, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a3; (void)a4; (void)a5; (void)a6;
    if (status_ptr != 0 && !user_range_valid(status_ptr, sizeof(uint64_t), true)) {
        return (uint64_t)ZX_ERR(ZX_EFAULT);
    }
    uint64_t status = 0;
    uint32_t child = 0;
    int rc = process_wait((int64_t)pid, &status, &child);
    if (rc != VFS_OK) {
        return zx_error(rc);
    }
    if (status_ptr != 0 && !copy_to_user(status_ptr, &status, sizeof(status))) {
        return (uint64_t)ZX_ERR(ZX_EFAULT);
    }
    return child;
}

static uint64_t sys_pipe(uint64_t ufds, uint64_t a2, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a2; (void)a3; (void)a4; (void)a5; (void)a6;
    if (ufds == 0 || !user_range_valid(ufds, sizeof(int) * 2u, true)) {
        return (uint64_t)ZX_ERR(ZX_EFAULT);
    }
    process_t *p = process_current();
    pipe_t *pp = pipe_create();
    if (pp == NULL) {
        return (uint64_t)ZX_ERR(ZX_EMFILE);
    }
    int rfd = fd_alloc_kind(&p->fds, FD_KIND_PIPE_R, pp);
    if (rfd < 0) {
        pipe_abandon(pp); /* no descriptor references the pipe yet */
        return (uint64_t)ZX_ERR(ZX_EMFILE);
    }
    pipe_ref_read(pp);
    int wfd = fd_alloc_kind(&p->fds, FD_KIND_PIPE_W, pp);
    if (wfd < 0) {
        (void)fd_close(&p->fds, (uint32_t)rfd);
        return (uint64_t)ZX_ERR(ZX_EMFILE);
    }
    pipe_ref_write(pp);
    int fds[2] = { rfd, wfd };
    if (!copy_to_user(ufds, fds, sizeof(fds))) {
        (void)fd_close(&p->fds, (uint32_t)rfd);
        (void)fd_close(&p->fds, (uint32_t)wfd);
        return (uint64_t)ZX_ERR(ZX_EFAULT);
    }
    return 0;
}

static uint64_t sys_dup2(uint64_t oldfd, uint64_t newfd, uint64_t a3,
                         uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a3; (void)a4; (void)a5; (void)a6;
    if (oldfd >= FD_MAX || newfd >= FD_MAX) {
        return (uint64_t)ZX_ERR(ZX_EBADF);
    }
    int rc = fd_dup2(&process_current()->fds, (uint32_t)oldfd, (uint32_t)newfd);
    if (rc == VFS_EINVAL) {
        return (uint64_t)ZX_ERR(ZX_EBADF);
    }
    return (uint64_t)rc;
}

static uint64_t sys_mkdir(uint64_t path, uint64_t mode, uint64_t a3,
                          uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)mode; (void)a3; (void)a4; (void)a5; (void)a6;
    char kpath[VFS_PATH_MAX];
    int rc = copy_user_string(path, kpath, sizeof(kpath));
    if (rc != VFS_OK) {
        return zx_error(rc);
    }
    return zx_error(vfs_mkdir(kpath, 0x4000u));
}

static uint64_t sys_getdents(uint64_t fd, uint64_t buf, uint64_t len,
                             uint64_t a4, uint64_t a5, uint64_t a6)
{
    (void)a4; (void)a5; (void)a6;
    if (fd >= FD_MAX) {
        return (uint64_t)ZX_ERR(ZX_EBADF);
    }
    vfs_file_t *f = fd_get(&process_current()->fds, (uint32_t)fd);
    if (f == NULL) {
        return (uint64_t)ZX_ERR(ZX_EBADF);
    }
    uint64_t max = len / sizeof(zx_dirent_t);
    if (max == 0) {
        return (uint64_t)ZX_ERR(ZX_EINVAL);
    }
    if (max > 16) {
        max = 16;
    }
    uint32_t index = (uint32_t)f->pos;
    uint64_t written = 0;
    for (uint64_t i = 0; i < max; i++) {
        char name[VFS_NAME_MAX];
        uint32_t mode = 0;
        uint64_t ino = 0;
        int rc = vfs_readdir_file(f, index, name, sizeof(name), &mode, &ino);
        if (rc == VFS_ENOENT) {
            break;
        }
        if (rc != VFS_OK) {
            return written != 0 ? written : zx_error(rc);
        }
        zx_dirent_t de;
        memset(&de, 0, sizeof(de));
        de.ino = ino;
        de.mode = mode;
        size_t nl = strlen(name);
        if (nl > sizeof(de.name) - 1) nl = sizeof(de.name) - 1;
        memcpy(de.name, name, nl);
        de.name_len = (uint32_t)nl;
        if (!copy_to_user(buf + written, &de, sizeof(de))) {
            return written != 0 ? written : (uint64_t)ZX_ERR(ZX_EFAULT);
        }
        written += sizeof(de);
        index++;
    }
    f->pos = index;
    return written;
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
    syscall_register(SYS_OPEN,   "open",   sys_open);
    syscall_register(SYS_READ,   "read",   sys_read);
    syscall_register(SYS_CLOSE,  "close",  sys_close);
    syscall_register(SYS_STAT,   "stat",   sys_stat);
    syscall_register(SYS_SEEK,   "seek",   sys_seek);
    syscall_register(SYS_GETDENTS, "getdents", sys_getdents);
    syscall_register(SYS_MKDIR,  "mkdir",  sys_mkdir);
    syscall_register(SYS_UNLINK, "unlink", sys_unlink);
    syscall_register(SYS_RMDIR,  "rmdir",  sys_rmdir);
    syscall_register(SYS_RENAME, "rename", sys_rename);
    syscall_register(SYS_TRUNCATE, "truncate", sys_truncate);
    syscall_register(SYS_WAIT,   "wait",   sys_wait);
    syscall_register(SYS_SPAWN,  "spawn",  sys_spawn);
    syscall_register(SYS_PROCLIST, "proclist", sys_proclist);
    syscall_register(SYS_PIPE,   "pipe",   sys_pipe);
    syscall_register(SYS_DUP2,   "dup2",   sys_dup2);
    syscall_register(SYS_INPUT,  "input",  sys_input);
    syscall_register(SYS_SHM,    "shm",    sys_shm);
    syscall_register(SYS_DISPLAY, "display", sys_display);
}
