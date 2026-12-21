/*
 * ZenoxOS shared-memory + display test.
 *
 * Parent: creates a shared object, writes a pattern, spawns a child that maps
 * the same handle, waits, and verifies the child's answer is visible.
 * Child: maps the handle passed in argv, validates the pattern, writes back.
 * Also exercises display info/acquire/present/release and invalid requests.
 */
#include "zxlib.h"

#define SHM_BYTES 4096

static int parse_u64(const char *s, zx_u64 *out)
{
    zx_u64 v = 0;
    if (s == 0 || *s == 0) {
        return -1;
    }
    for (; *s; s++) {
        if (*s < '0' || *s > '9') {
            return -1;
        }
        v = v * 10u + (zx_u64)(*s - '0');
    }
    *out = v;
    return 0;
}

static int child_main(const char *handle_str)
{
    zx_u64 handle = 0;
    if (parse_u64(handle_str, &handle) != 0) {
        printf("shmtest child: bad handle\n");
        return 1;
    }
    zx_shm_result_t res;
    if (zx_shm(ZX_SHM_MAP, handle, &res) < 0) {
        printf("shmtest child: map failed\n");
        return 1;
    }
    volatile unsigned char *p = (volatile unsigned char *)res.address;
    if (res.size != SHM_BYTES || p[0] != 0xAB || p[1] != 0xCD || p[SHM_BYTES - 1] != 0xEF) {
        printf("shmtest child: pattern mismatch\n");
        return 1;
    }
    p[0] = 0x12;
    p[SHM_BYTES - 1] = 0x34;
    printf("shmtest child: mapped at 0x%lx size=%lu\n",
           (unsigned long)res.address, (unsigned long)res.size);
    return 0;
}

int main(int argc, char **argv, char **envp)
{
    if (argc >= 3 && strcmp(argv[1], "child") == 0) {
        return child_main(argv[2]);
    }

    int failures = 0;

    /* ---- shared memory ---- */
    zx_shm_result_t res;
    if (zx_shm(ZX_SHM_CREATE, 0, &res) != -ZX_EINVAL) {
        failures++;
        printf("shmtest: zero size accepted\n");
    }
    if (zx_shm(ZX_SHM_MAP, 0xDEADBEEFul, &res) != -ZX_EBADF) {
        failures++;
        printf("shmtest: bogus handle accepted\n");
    }
    if (zx_shm(ZX_SHM_CREATE, SHM_BYTES, &res) < 0) {
        printf("shmtest: create failed\n");
        return 1;
    }
    const zx_u64 handle = res.handle;
    volatile unsigned char *p = (volatile unsigned char *)res.address;
    p[0] = 0xAB;
    p[1] = 0xCD;
    p[SHM_BYTES - 1] = 0xEF;

    char hbuf[24];
    itoa((long)handle, hbuf, 10);
    char *child_argv[] = { "/SHMTEST.ELF", "child", hbuf, 0 };
    long pid = zx_spawn("/SHMTEST.ELF", child_argv, envp);
    if (pid < 0) {
        printf("shmtest: spawn failed %ld\n", pid);
        return 1;
    }
    zx_u64 status = 0;
    if (zx_wait(pid, &status) != pid || status != 0) {
        failures++;
        printf("shmtest: child failed (status %lu)\n", (unsigned long)status);
    }
    if (p[0] != 0x12 || p[SHM_BYTES - 1] != 0x34) {
        failures++;
        printf("shmtest: child writes not visible\n");
    }
    zx_shm_result_t info;
    if (zx_shm(ZX_SHM_INFO, handle, &info) < 0 || info.refs != 1 || info.size != SHM_BYTES) {
        failures++;
        printf("shmtest: info mismatch refs=%lu\n", (unsigned long)info.refs);
    }
    if (zx_shm(ZX_SHM_UNMAP, handle, 0) < 0) {
        failures++;
    }

    /* ---- display ---- */
    zx_display_info_t dinfo;
    if (zx_display(ZX_DISPLAY_INFO, &dinfo) < 0) {
        failures++;
        printf("shmtest: display info failed\n");
    } else if (dinfo.width == 0 || dinfo.height == 0 || dinfo.bpp != 4 || dinfo.pitch < dinfo.width * 4) {
        failures++;
        printf("shmtest: display info invalid\n");
    }

    /* Presenting without ownership is refused. */
    static unsigned char pixels[8 * 8 * 4];
    memset(pixels, 0x80, sizeof(pixels)); /* gray: no pure-white pixels */
    zx_display_blit_t blit;
    memset(&blit, 0, sizeof(blit));
    blit.address = (zx_u64)(zx_u64)pixels;
    blit.x = 1272;
    blit.y = 8;
    blit.w = 8;
    blit.h = 8;
    blit.pitch = 8 * 4;
    blit.format = dinfo.format;
    if (zx_display_present(&blit) != -ZX_EPERM) {
        failures++;
        printf("shmtest: present without ownership accepted\n");
    }
    if (zx_display(ZX_DISPLAY_ACQUIRE, &dinfo) < 0 || dinfo.owned != 1) {
        failures++;
        printf("shmtest: acquire failed\n");
    } else {
        long prc = zx_display_present(&blit);
        if (prc != 0) {
            failures++;
            printf("shmtest: valid present rejected (%ld)\n", prc);
        }
        blit.w = 64; /* out of bounds */
        if (zx_display_present(&blit) != -ZX_EINVAL) {
            failures++;
            printf("shmtest: out-of-bounds present accepted\n");
        }
        blit.w = 8;
        blit.pitch = 4; /* too small for 8 pixels */
        if (zx_display_present(&blit) != -ZX_EINVAL) {
            failures++;
            printf("shmtest: short pitch accepted\n");
        }
        blit.pitch = 8 * 4;
        blit.address = 0x1000; /* unmapped user address */
        if (zx_display_present(&blit) != -ZX_EINVAL) {
            failures++;
            printf("shmtest: bad source accepted\n");
        }
        if (zx_display(ZX_DISPLAY_RELEASE, 0) < 0) {
            failures++;
        }
    }

    printf("shmtest: %s (handle=%lu, display %ux%u)\n",
           failures == 0 ? "all checks passed" : "FAILURES",
           (unsigned long)handle, (unsigned)dinfo.width, (unsigned)dinfo.height);
    return failures;
}
