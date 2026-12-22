/*
 * ZenoxOS user-space library test: exercises the runtime in ring 3.
 * Exits 0 when every check passes, otherwise the number of failures.
 */
#include "zxlib.h"

static int g_failures;

static void check(int ok, int line, const char *what)
{
    if (!ok) {
        g_failures++;
        printf("libtest FAIL line %d: %s\n", line, what);
    }
}

#define CHECK(cond) check((cond) ? 1 : 0, __LINE__, #cond)

static int user_window_ok(const void *p)
{
    zx_u64 v = (zx_u64)p;
    return v >= 0x0000400000000000ul && v < 0x0000410000000000ul;
}

int main(int argc, char **argv, char **envp)
{
    (void)argc;
    (void)argv;
    (void)envp;

    /* strings */
    CHECK(strlen("") == 0);
    CHECK(strlen("abc") == 3);
    CHECK(strcmp("abc", "abc") == 0);
    CHECK(strcmp("abc", "abd") < 0);
    CHECK(strcmp("abd", "abc") > 0);
    CHECK(strncmp("abcdef", "abcxyz", 3) == 0);
    CHECK(strncmp("abcdef", "abcxyz", 4) != 0);
    char sbuf[32];
    CHECK(strcmp(strcpy(sbuf, "hello"), "hello") == 0);
    memset(sbuf, 'X', sizeof(sbuf));
    CHECK(strncmp(strncpy(sbuf, "ab", 4), "ab\0\0", 4) == 0);
    CHECK(strcmp(strcat(strcpy(sbuf, "foo"), "bar"), "foobar") == 0);
    CHECK(strchr("hello", 'l') != 0 && strchr("hello", 'l')[1] == 'l');
    CHECK(strchr("hello", 'z') == 0);

    /* memory */
    {
        unsigned char a[16] = { 0 };
        unsigned char b[16] = { 0 };
        memset(a, 0x5A, sizeof(a));
        CHECK(memcmp(a, a, 16) == 0);
        memcpy(b, a, 16);
        CHECK(memcmp(a, b, 16) == 0);
        memset(b, 0, sizeof(b));
        CHECK(memcmp(a, b, 16) != 0);
        for (int i = 0; i < 16; i++) b[i] = (unsigned char)i;
        memmove(b + 4, b, 8); /* overlapping, forward */
        CHECK(b[4] == 0 && b[11] == 7);
        for (int i = 0; i < 16; i++) b[i] = (unsigned char)i;
        memmove(b, b + 4, 8); /* overlapping, backward */
        CHECK(b[0] == 4 && b[7] == 11);
    }

    /* heap */
    {
        size_t base = zx_heap_used();
        unsigned char *p = (unsigned char *)malloc(100);
        CHECK(p != 0);
        CHECK(user_window_ok(p));
        CHECK(((zx_u64)p & 15u) == 0);
        memset(p, 0xAB, 100);
        CHECK(p[0] == 0xAB && p[99] == 0xAB);
        unsigned char *q = (unsigned char *)calloc(10, 10);
        CHECK(q != 0);
        int zeroed = 1;
        for (int i = 0; i < 100; i++) if (q[i] != 0) zeroed = 0;
        CHECK(zeroed);
        p = (unsigned char *)realloc(p, 400);
        CHECK(p != 0 && p[0] == 0xAB && p[99] == 0xAB);
        p = (unsigned char *)realloc(p, 50);
        CHECK(p != 0 && p[0] == 0xAB);
        free(p);
        free(q);
        free(NULL);
        CHECK(zx_heap_used() == base);
        CHECK(zx_heap_peak() > base);
        CHECK(malloc((size_t)-1) == 0);                 /* failure, no crash */
        CHECK(calloc((size_t)-1, 2) == 0);              /* multiplication overflow */
        CHECK(malloc(zx_heap_size() * 2) == 0);         /* beyond the arena */
        p = (unsigned char *)malloc(16);
        free(p);
        free(p); /* double free is ignored, not fatal */
    }

    /* numeric conversion */
    {
        char nb[40];
        CHECK(strcmp(itoa(0, nb, 10), "0") == 0);
        CHECK(strcmp(itoa(1234, nb, 10), "1234") == 0);
        CHECK(strcmp(itoa(-45, nb, 10), "-45") == 0);
        CHECK(strcmp(itoa(255, nb, 16), "ff") == 0);
        CHECK(strcmp(utoa(0xABCDul, nb, 16), "abcd") == 0);
        char *end = 0;
        CHECK(strtol("123", &end, 10) == 123 && *end == 0);
        CHECK(strtol("-77x", &end, 10) == -77 && *end == 'x');
        CHECK(strtol("0x1f", &end, 0) == 31);
        CHECK(strtol("zz", &end, 10) == 0 && end != 0 && *end == 'z'); /* no digits */
        CHECK(atoi("42") == 42);
        (void)strtol("999999999999999999999999", &end, 10); /* overflow detected internally */
        CHECK(*end == 0);
    }

    /* formatting */
    {
        char fb[128];
        int n = snprintf(fb, sizeof(fb), "%s|%c|%d|%i|%u|%x|%X|%%", "s", 'c', -5, 6, 7u, 0xab, 0xcd);
        CHECK(strcmp(fb, "s|c|-5|6|7|ab|CD|%") == 0);
        CHECK(n == (int)strlen(fb));
        snprintf(fb, sizeof(fb), "%05d", 42);
        CHECK(strcmp(fb, "00042") == 0);
        snprintf(fb, sizeof(fb), "[%-4d]", 7);
        CHECK(strcmp(fb, "[7   ]") == 0);
        void *ptr = (void *)0x1234;
        snprintf(fb, sizeof(fb), "%p", ptr);
        CHECK(strcmp(fb, "0x0000000000001234") == 0);
        snprintf(fb, sizeof(fb), "%q %");
        CHECK(strcmp(fb, "%q %") == 0); /* unsupported specifier kept literally */
        snprintf(fb, 4, "abcdef");
        CHECK(strcmp(fb, "abc") == 0);  /* bounded */
    }

    /* syscalls and file I/O through the runtime */
    {
        CHECK(zx_getpid() > 0);
        CHECK(zx_yield() == 0);
        CHECK(zx_sleep(1) == 0);
        CHECK(zx_sleep(0) == -ZX_EINVAL);

        long fd = zx_open("/HELLO.TXT", ZX_O_RDONLY);
        CHECK(fd >= 0);
        if (fd >= 0) {
            char buf[64];
            long n = zx_read(fd, buf, sizeof(buf) - 1);
            CHECK(n > 0);
            if (n > 0) {
                buf[n] = 0;
                CHECK(strlen(buf) == (size_t)n);
            }
            CHECK(zx_seek(fd, 0, ZX_SEEK_SET) == 0);
            CHECK(zx_close(fd) == 0);
            CHECK(zx_close(fd) == -ZX_EBADF);
            CHECK(zx_read(fd, buf, 1) == -ZX_EBADF);
        }
        CHECK(zx_open(0, 0) == -ZX_EINVAL);
        CHECK(zx_open("/NO_SUCH_FILE", ZX_O_RDONLY) == -ZX_ENOENT);

        zx_stat_t st;
        CHECK(zx_stat("/HELLO.TXT", &st) == 0 && st.size > 0 && (st.mode & ZX_MODE_FILE));
        CHECK(zx_stat("/", &st) == 0 && (st.mode & ZX_MODE_DIR));

        long dfd = zx_open("/", ZX_O_RDONLY);
        CHECK(dfd >= 0);
        if (dfd >= 0) {
            zx_dirent_t de[4];
            long n = zx_getdents(dfd, de, sizeof(de));
            CHECK(n >= (long)sizeof(zx_dirent_t));
            CHECK(de[0].name_len > 0 && de[0].name_len < sizeof(de[0].name));
            CHECK(zx_close(dfd) == 0);
        }
    }

    /* pipes and descriptor duplication (ring 3) */
    {
        int fds[2];
        char pb[8];
        CHECK(zx_pipe(fds) == 0);
        CHECK(fds[0] >= 3 && fds[1] >= 3 && fds[0] != fds[1]);
        CHECK(zx_write(fds[1], "abc", 3) == 3);
        CHECK(zx_close(fds[1]) == 0);
        CHECK(zx_read(fds[0], pb, sizeof(pb)) == 3 && memcmp(pb, "abc", 3) == 0);
        CHECK(zx_read(fds[0], pb, sizeof(pb)) == 0); /* EOF */
        CHECK(zx_close(fds[0]) == 0);

        int fds2[2];
        CHECK(zx_pipe(fds2) == 0);
        CHECK(zx_dup2(fds2[1], 7) == 7);
        CHECK(zx_close(fds2[1]) == 0);
        CHECK(zx_write(7, "xy", 2) == 2);
        CHECK(zx_close(7) == 0);
        CHECK(zx_read(fds2[0], pb, 2) == 2 && memcmp(pb, "xy", 2) == 0);
        CHECK(zx_close(fds2[0]) == 0);

        int fds3[2];
        CHECK(zx_pipe(fds3) == 0);
        CHECK(zx_close(fds3[0]) == 0);
        CHECK(zx_write(fds3[1], "z", 1) == -ZX_EPIPE);
        CHECK(zx_close(fds3[1]) == 0);
        CHECK(zx_pipe(0) == -ZX_EINVAL);
        /* non-blocking reads: EAGAIN when empty, data when present, EOF after close */
        int fds4[2];
        char nb[4];
        CHECK(zx_pipe(fds4) == 0);
        CHECK(zx_read_flags(fds4[0], nb, sizeof(nb), ZX_READ_NONBLOCK) == -ZX_EAGAIN);
        CHECK(zx_write(fds4[1], "hi", 2) == 2);
        CHECK(zx_read_flags(fds4[0], nb, sizeof(nb), ZX_READ_NONBLOCK) == 2);
        CHECK(zx_read_flags(fds4[0], nb, sizeof(nb), ZX_READ_NONBLOCK) == -ZX_EAGAIN);
        CHECK(zx_close(fds4[1]) == 0);
        CHECK(zx_read_flags(fds4[0], nb, sizeof(nb), ZX_READ_NONBLOCK) == 0); /* EOF */
        CHECK(zx_close(fds4[0]) == 0);
        CHECK(zx_dup2(99, 5) == -ZX_EBADF);
    }

    /* dup2(fd, fd) keeps the descriptor and its references */
    {
        int f2[2];
        CHECK(zx_pipe(f2) == 0);
        CHECK(zx_dup2(f2[1], f2[1]) == f2[1]);
        CHECK(zx_write(f2[1], "q", 1) == 1);
        CHECK(zx_close(f2[0]) == 0);
        CHECK(zx_write(f2[1], "q", 1) == -ZX_EPIPE); /* only one write reference existed */
        CHECK(zx_close(f2[1]) == 0);
    }

    /* wide descriptor values must not alias a real descriptor */
    {
        int fd0 = zx_open("/HELLO.TXT", ZX_O_RDONLY);
        CHECK(fd0 >= 3);
        if (fd0 >= 3) {
            CHECK(zx_syscall(ZX_SYS_CLOSE, (long)(0x100000000ul + (zx_u64)fd0), 0, 0, 0, 0, 0) == -ZX_EBADF);
            CHECK(zx_syscall(ZX_SYS_DUP2, (long)(0x100000000ul + (zx_u64)fd0), 5, 0, 0, 0, 0) == -ZX_EBADF);
            char cx = 0;
            CHECK(zx_read(fd0, &cx, 1) == 1); /* still open */
            CHECK(zx_close(fd0) == 0);
        }
    }

    /* pipe failure cleanup: a full descriptor table must not leak pipe objects */
    {
        int held[16];
        int nheld = 0;
        int f2[2];
        while (nheld + 2 <= 16 && zx_pipe(f2) == 0) {
            held[nheld++] = f2[0];
            held[nheld++] = f2[1];
        }
        for (int i = 0; i < 24; i++) {
            int tmp[2];
            CHECK(zx_pipe(tmp) < 0); /* table full: must fail cleanly */
        }
        for (int i = 0; i < nheld; i++) {
            CHECK(zx_close(held[i]) == 0);
        }
        for (int round = 0; round < 8; round++) {
            int t2[2];
            CHECK(zx_pipe(t2) == 0); /* the pool was not consumed by the failures */
            CHECK(zx_close(t2[0]) == 0);
            CHECK(zx_close(t2[1]) == 0);
        }
    }

    if (g_failures == 0) {
        printf("libtest: all checks passed\n");
    } else {
        printf("libtest: %d failure(s)\n", g_failures);
    }
    return g_failures;
}
