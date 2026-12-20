/*
 * ZenoxOS init process: the first ring-3 program that uses the file syscalls.
 *
 * It reads a known file, then either creates the persistence file and writes
 * a deterministic payload, or - if it already exists - verifies it byte for
 * byte. A same-image reboot must therefore print "created" once and
 * "verified ZENOX-PERSIST-42" on every following boot.
 *
 * No libc, no kernel headers, no direct device access: only SYS_* calls.
 */

typedef unsigned long u64;
typedef long i64;
typedef unsigned int u32;

#define O_RDONLY 0
#define O_RDWR   2
#define O_CREAT  0x40
#define O_TRUNC  0x200

static const char k_payload[] = "ZENOX-PERSIST-42";
#define PAYLOAD_LEN 16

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

static i64 zx_open(const char *path, i64 flags)
{
    return zx_syscall3(6, (i64)(u64)path, flags, 0);
}

static i64 zx_read(i64 fd, void *buf, u64 len)
{
    return zx_syscall3(7, fd, (i64)(u64)buf, (i64)len);
}

static i64 zx_write(i64 fd, const void *buf, u64 len)
{
    return zx_syscall3(2, fd, (i64)(u64)buf, (i64)len);
}

static i64 zx_seek(i64 fd, i64 offset, i64 whence)
{
    return zx_syscall3(10, fd, offset, whence);
}

static i64 zx_close(i64 fd)
{
    return zx_syscall3(8, fd, 0, 0);
}

static i64 zx_mkdir(const char *path)
{
    return zx_syscall3(12, (i64)(u64)path, 0, 0);
}

typedef struct {
    u64 size;
    u64 ino;
    u32 mode;
    u32 pad;
} zx_stat_t;

static i64 zx_stat(const char *path, zx_stat_t *st)
{
    return zx_syscall3(9, (i64)(u64)path, (i64)(u64)st, 0);
}

static i64 zx_unlink(const char *path)
{
    return zx_syscall3(13, (i64)(u64)path, 0, 0);
}

static i64 zx_rename(const char *src, const char *dst)
{
    return zx_syscall3(15, (i64)(u64)src, (i64)(u64)dst, 0);
}

static i64 zx_truncate(const char *path, u64 size)
{
    return zx_syscall3(16, (i64)(u64)path, (i64)size, 0);
}

__attribute__((noreturn)) static void zx_exit(i64 status)
{
    zx_syscall3(1, status, 0, 0);
    for (;;) {
    }
}

static u64 kstrlen(const char *s)
{
    u64 n = 0;
    while (s[n]) {
        n++;
    }
    return n;
}

static void say(const char *s)
{
    (void)zx_write(1, s, kstrlen(s));
}

static int same(const char *a, const char *b, u64 n)
{
    for (u64 i = 0; i < n; i++) {
        if (a[i] != b[i]) {
            return 0;
        }
    }
    return 1;
}

__attribute__((noreturn)) void _start(void)
{
    char buf[64];

    /* 1. Open a known existing file and display it. */
    const char *hello_path = "/HELLO.TXT";
    i64 fd = zx_open(hello_path, O_RDONLY);
    if (fd >= 0) {
        i64 n = zx_read(fd, buf, sizeof(buf));
        say("init: hello: ");
        if (n > 0) {
            (void)zx_write(1, buf, (u64)n);
        } else {
            say("(read failed)");
        }
        (void)zx_close(fd);
    } else {
        say("init: hello: open failed\n");
    }

    /* 2. Existing persistence file: verify it. */
    const char *path = "/PERSIST.TXT";
    fd = zx_open(path, O_RDONLY);
    if (fd >= 0) {
        i64 n = zx_read(fd, buf, sizeof(buf));
        (void)zx_close(fd);
        zx_stat_t dst;
        if (zx_stat("/ZDATA", &dst) < 0 || (dst.mode & 0x4000u) == 0) {
            say("init: directory verify FAILED\n");
            zx_exit(6);
        }
        if (n == PAYLOAD_LEN && same(buf, k_payload, PAYLOAD_LEN)) {
            if (zx_unlink("/ZDEL.TXT") != 0) {
                say("init: unlink FAILED\n");
                zx_exit(8);
            }
            say("init: removed ZDEL.TXT\n");
            if (zx_rename("/ZREN.TXT", "/ZREN2.TXT") != 0) {
                say("init: rename FAILED\n");
                zx_exit(9);
            }
            i64 rfd = zx_open("/ZREN2.TXT", O_RDONLY);
            char rbuf[16];
            i64 rn = rfd >= 0 ? zx_read(rfd, rbuf, sizeof(rbuf)) : -1;
            if (rfd >= 0) {
                (void)zx_close(rfd);
            }
            if (rn != 9 || !same(rbuf, "rename-me", 9)) {
                say("init: renamed content FAILED\n");
                zx_exit(10);
            }
            (void)zx_unlink("/ZREN2.TXT");
            say("init: renamed ZREN.TXT\n");

            i64 lfd = zx_open("/Persist Long Name.txt", O_RDONLY);
            char lbuf[32];
            i64 ln = lfd >= 0 ? zx_read(lfd, lbuf, sizeof(lbuf)) : -1;
            if (lfd >= 0) {
                (void)zx_close(lfd);
            }
            if (ln != 16 || !same(lbuf, "persist-lfn-data", 16)) {
                say("init: lfn verify FAILED\n");
                zx_exit(11);
            }
            (void)zx_unlink("/Persist Long Name.txt");
            say("init: lfn verified\n");

            if (zx_truncate("/TRUNC.TXT", 10) != 0) {
                say("init: truncate FAILED\n");
                zx_exit(12);
            }
            zx_stat_t tst;
            if (zx_stat("/TRUNC.TXT", &tst) < 0 || tst.size != 10) {
                say("init: truncate size FAILED\n");
                zx_exit(13);
            }
            i64 tfd = zx_open("/TRUNC.TXT", O_RDONLY);
            char tbuf[16];
            i64 tn = tfd >= 0 ? zx_read(tfd, tbuf, sizeof(tbuf)) : -1;
            if (tfd >= 0) {
                (void)zx_close(tfd);
            }
            if (tn != 10 || !same(tbuf, "0123456789", 10)) {
                say("init: truncate content FAILED\n");
                zx_exit(14);
            }
            say("init: truncated\n");
            say("init: verified ZENOX-PERSIST-42\n");
            zx_exit(0);
        }
        say("init: verify FAILED\n");
        zx_exit(2);
    }

    /* 3. Create it, write, seek back, read back and verify. */
    i64 drc = zx_mkdir("/ZDATA");
    if (drc < 0 && drc != -17) { /* -EEXIST is fine */
        say("init: mkdir failed\n");
        zx_exit(7);
    }

    fd = zx_open(path, O_RDWR | O_CREAT | O_TRUNC);
    if (fd < 0) {
        say("init: create failed\n");
        zx_exit(3);
    }
    i64 written = zx_write(fd, k_payload, PAYLOAD_LEN);
    if (zx_seek(fd, 0, 0) < 0) {
        say("init: seek failed\n");
        (void)zx_close(fd);
        zx_exit(4);
    }
    i64 n = zx_read(fd, buf, sizeof(buf));
    (void)zx_close(fd);
    if (written != PAYLOAD_LEN || n != PAYLOAD_LEN || !same(buf, k_payload, PAYLOAD_LEN)) {
        say("init: write/readback FAILED\n");
        zx_exit(5);
    }
    i64 zfd = zx_open("/ZDEL.TXT", O_RDWR | O_CREAT | O_TRUNC);
    if (zfd >= 0) {
        (void)zx_write(zfd, "delete-me", 9);
        (void)zx_close(zfd);
    }
    i64 rfd = zx_open("/ZREN.TXT", O_RDWR | O_CREAT | O_TRUNC);
    if (rfd >= 0) {
        (void)zx_write(rfd, "rename-me", 9);
        (void)zx_close(rfd);
    }
    i64 lfd = zx_open("/Persist Long Name.txt", O_RDWR | O_CREAT | O_TRUNC);
    if (lfd >= 0) {
        (void)zx_write(lfd, "persist-lfn-data", 16);
        (void)zx_close(lfd);
    }
    i64 tfd = zx_open("/TRUNC.TXT", O_RDWR | O_CREAT | O_TRUNC);
    if (tfd >= 0) {
        (void)zx_write(tfd, "0123456789abcdef0123456789abcdef", 32);
        (void)zx_close(tfd);
    }
    say("init: created ZENOX-PERSIST-42\n");
    zx_exit(0);
}
