/*
 * ZenoxOS init process (runtime-based): reads a known file, then creates or
 * verifies /PERSIST.TXT. A same-image reboot prints "created" once and
 * "verified ZENOX-PERSIST-42" afterwards.
 */
#include "zxlib.h"

static const char k_payload[] = "ZENOX-PERSIST-42";
#define PAYLOAD_LEN 16

static int check_dir(const char *path)
{
    zx_stat_t st;
    if (zx_stat(path, &st) < 0) {
        return -1;
    }
    return (st.mode & ZX_MODE_DIR) ? 0 : -1;
}

int main(int argc, char **argv, char **envp)
{
    (void)argc;
    (void)argv;
    (void)envp;
    char buf[64];

    long fd = zx_open("/HELLO.TXT", ZX_O_RDONLY);
    if (fd >= 0) {
        long n = zx_read(fd, buf, sizeof(buf) - 1);
        (void)zx_close(fd);
        if (n > 0) {
            buf[n] = '\0';
            printf("init: hello: %s", buf);
        } else {
            printf("init: hello: read failed\n");
        }
    } else {
        printf("init: hello: open failed\n");
    }

    fd = zx_open("/PERSIST.TXT", ZX_O_RDONLY);
    if (fd >= 0) {
        long n = zx_read(fd, buf, sizeof(buf));
        (void)zx_close(fd);
        if (check_dir("/ZDATA") != 0) {
            printf("init: directory verify FAILED\n");
            return 6;
        }
        if (n == PAYLOAD_LEN && memcmp(buf, k_payload, PAYLOAD_LEN) == 0) {
            if (zx_unlink("/ZDEL.TXT") != 0) {
                printf("init: unlink FAILED\n");
                return 8;
            }
            printf("init: removed ZDEL.TXT\n");

            if (zx_rename("/ZREN.TXT", "/ZREN2.TXT") != 0) {
                printf("init: rename FAILED\n");
                return 9;
            }
            {
                long rfd = zx_open("/ZREN2.TXT", ZX_O_RDONLY);
                char rbuf[16];
                long rn = rfd >= 0 ? zx_read(rfd, rbuf, sizeof(rbuf)) : -1;
                if (rfd >= 0) {
                    (void)zx_close(rfd);
                }
                if (rn != 9 || memcmp(rbuf, "rename-me", 9) != 0) {
                    printf("init: renamed content FAILED\n");
                    return 10;
                }
            }
            (void)zx_unlink("/ZREN2.TXT");
            printf("init: renamed ZREN.TXT\n");

            long lfd = zx_open("/Persist Long Name.txt", ZX_O_RDONLY);
            char lbuf[32];
            long ln = lfd >= 0 ? zx_read(lfd, lbuf, sizeof(lbuf)) : -1;
            if (lfd >= 0) {
                (void)zx_close(lfd);
            }
            if (ln != 16 || memcmp(lbuf, "persist-lfn-data", 16) != 0) {
                printf("init: lfn verify FAILED\n");
                return 11;
            }
            (void)zx_unlink("/Persist Long Name.txt");
            printf("init: lfn verified\n");

            if (zx_truncate("/TRUNC.TXT", 10) != 0) {
                printf("init: truncate FAILED\n");
                return 12;
            }
            zx_stat_t tst;
            if (zx_stat("/TRUNC.TXT", &tst) < 0 || tst.size != 10) {
                printf("init: truncate size FAILED\n");
                return 13;
            }
            long tfd = zx_open("/TRUNC.TXT", ZX_O_RDONLY);
            char tbuf[16];
            long tn = tfd >= 0 ? zx_read(tfd, tbuf, sizeof(tbuf)) : -1;
            if (tfd >= 0) {
                (void)zx_close(tfd);
            }
            if (tn != 10 || memcmp(tbuf, "0123456789", 10) != 0) {
                printf("init: truncate content FAILED\n");
                return 14;
            }
            printf("init: truncated\n");
            printf("init: verified ZENOX-PERSIST-42\n");
            return 0;
        }
        printf("init: verify FAILED\n");
        return 2;
    }

    long drc = zx_mkdir("/ZDATA");
    if (drc != 0 && drc != -ZX_EEXIST) {
        printf("init: mkdir failed\n");
        return 7;
    }
    fd = zx_open("/PERSIST.TXT", ZX_O_RDWR | ZX_O_CREAT | ZX_O_TRUNC);
    if (fd < 0) {
        printf("init: create failed\n");
        return 3;
    }
    long written = zx_write(fd, k_payload, PAYLOAD_LEN);
    if (zx_seek(fd, 0, ZX_SEEK_SET) < 0) {
        printf("init: seek failed\n");
        (void)zx_close(fd);
        return 4;
    }
    long n = zx_read(fd, buf, sizeof(buf));
    (void)zx_close(fd);
    if (written != PAYLOAD_LEN || n != PAYLOAD_LEN || memcmp(buf, k_payload, PAYLOAD_LEN) != 0) {
        printf("init: write/readback FAILED\n");
        return 5;
    }

    long rfd = zx_open("/ZREN.TXT", ZX_O_RDWR | ZX_O_CREAT | ZX_O_TRUNC);
    if (rfd >= 0) {
        (void)zx_write(rfd, "rename-me", 9);
        (void)zx_close(rfd);
    }
    long zfd = zx_open("/ZDEL.TXT", ZX_O_RDWR | ZX_O_CREAT | ZX_O_TRUNC);
    if (zfd >= 0) {
        (void)zx_write(zfd, "delete-me", 9);
        (void)zx_close(zfd);
    }
    long lfd = zx_open("/Persist Long Name.txt", ZX_O_RDWR | ZX_O_CREAT | ZX_O_TRUNC);
    if (lfd >= 0) {
        (void)zx_write(lfd, "persist-lfn-data", 16);
        (void)zx_close(lfd);
    }
    long tfd = zx_open("/TRUNC.TXT", ZX_O_RDWR | ZX_O_CREAT | ZX_O_TRUNC);
    if (tfd >= 0) {
        (void)zx_write(tfd, "0123456789abcdef0123456789abcdef", 32);
        (void)zx_close(tfd);
    }

    printf("init: created ZENOX-PERSIST-42\n");
    return 0;
}
