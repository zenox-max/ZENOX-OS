/*
 * ZenoxOS single-surface compositor client.
 *
 * Creates a double-buffered shared-memory surface, hands the capability to a
 * compositor it spawns over a pipe pair, commits damage-limited updates and
 * waits for buffer release acknowledgements. It never owns the display.
 *
 * Usage: SURFTEST.ELF [abort]
 *   abort - exit abruptly after the second commit (crash-recovery test).
 */
#include "zxlib.h"
#include "comp.h"

#define SURF_W 300
#define SURF_H 140
#define SURF_PITCH (SURF_W * 4)

static void put_gray(unsigned char *base, zx_u32 pitch, int x, int y, int w, int h, unsigned char v)
{
    for (int row = 0; row < h; row++) {
        unsigned char *line = base + (zx_u64)(y + row) * pitch + (zx_u64)x * 4u;
        for (int col = 0; col < w; col++) {
            line[col * 4 + 0] = v;
            line[col * 4 + 1] = v;
            line[col * 4 + 2] = v;
            line[col * 4 + 3] = 0;
        }
    }
}

/* 0 = expected reply, -1 = failure. Asynchronous notifications (focus,
 * input, scenario events) are skipped; errors and protocol mismatches are
 * not. */
static int expect_msg(int fd, zx_u32 type, comp_msg_t *m)
{
    for (;;) {
        if (comp_recv(fd, m) != 1) {
            printf("surftest: connection lost\n");
            return -1;
        }
        if (m->type == COMP_MSG_ERROR) {
            printf("surftest: compositor error %ld\n", (long)m->error);
            return -1;
        }
        if (m->type == COMP_MSG_FOCUS_GAINED || m->type == COMP_MSG_FOCUS_LOST ||
            m->type == COMP_MSG_INPUT || m->type == COMP_MSG_EVENT) {
            continue;
        }
        if (m->type != type) {
            printf("surftest: unexpected message %u (wanted %u)\n", m->type, type);
            return -1;
        }
        return 0;
    }
}

int main(int argc, char **argv, char **envp)
{
    const int abort_mode = argc > 1 && strcmp(argv[1], "abort") == 0;
    int failures = 0;

    int to_comp[2];
    int from_comp[2];
    if (zx_pipe(to_comp) != 0 || zx_pipe(from_comp) != 0) {
        printf("surftest: pipe creation failed\n");
        return 1;
    }
    char *cargv[] = { "/COMPOSITOR.ELF", 0 };
    const long cpid = zx_spawn_stdio("/COMPOSITOR.ELF", cargv, envp, to_comp[0], from_comp[1]);
    (void)zx_close(to_comp[0]);
    (void)zx_close(from_comp[1]);
    if (cpid < 0) {
        printf("surftest: compositor spawn failed (%ld)\n", cpid);
        return 1;
    }
    const int wr = to_comp[1];
    const int rd = from_comp[0];

    comp_msg_t m;
    comp_msg_init(&m, COMP_MSG_HELLO);
    if (comp_send(wr, &m) != 1 || expect_msg(rd, COMP_MSG_WELCOME, &m) != 0) {
        printf("surftest: handshake failed\n");
        return 1;
    }
    const zx_u32 display_format = m.format;
    printf("surftest: welcome version=%u display=%dx%d pitch=%u format=%u\n",
           (unsigned)m.version, (int)m.x, (int)m.y, (unsigned)m.w, (unsigned)m.format);

    zx_shm_result_t shm;
    const zx_u64 bytes = (zx_u64)SURF_PITCH * SURF_H * COMP_BUFFERS;
    if (zx_shm(ZX_SHM_CREATE, bytes, &shm) < 0) {
        printf("surftest: shared memory creation failed\n");
        return 1;
    }
    unsigned char *base = (unsigned char *)shm.address;
    put_gray(base, SURF_PITCH, 0, 0, SURF_W, SURF_H, 0x60);
    put_gray(base, SURF_PITCH, 0, 0, SURF_W, 2, 0xE0);
    put_gray(base, SURF_PITCH, 0, SURF_H - 2, SURF_W, 2, 0xE0);
    put_gray(base, SURF_PITCH, 0, 0, 2, SURF_H, 0xE0);
    put_gray(base, SURF_PITCH, SURF_W - 2, 0, 2, SURF_H, 0xE0);

    comp_msg_init(&m, COMP_MSG_CREATE);
    m.shm_handle = shm.handle;
    m.w = SURF_W;
    m.h = SURF_H;
    m.x = -1; /* let the compositor place it */
    m.y = -1;
    m.pitch = SURF_PITCH;
    m.format = display_format;
    if (comp_send(wr, &m) != 1 || expect_msg(rd, COMP_MSG_CREATED, &m) != 0) {
        printf("surftest: surface creation failed\n");
        return 1;
    }
    const int win_x = m.x;
    const int win_y = m.y;
    const zx_u32 window = m.window;
    printf("surftest: created surface %u at %d,%d size %dx%d\n",
           (unsigned)window, win_x, win_y, (int)m.w, (int)m.h);

    /* First frame: the whole surface. */
    comp_msg_init(&m, COMP_MSG_COMMIT);
    m.window = window;
    m.buffer = 0;
    m.damage_count = 1;
    m.damage[0][0] = 0;
    m.damage[0][1] = 0;
    m.damage[0][2] = SURF_W;
    m.damage[0][3] = SURF_H;
    if (comp_send(wr, &m) != 1) {
        printf("surftest: commit 0 failed\n");
        return 1;
    }
    printf("surftest: presented buffer 0\n");
    zx_sleep(20);

    /* Second frame: same image plus a small changed square, damage-limited. */
    memcpy(base + (zx_u64)SURF_PITCH * SURF_H, base, (zx_u64)SURF_PITCH * SURF_H);
    put_gray(base + (zx_u64)SURF_PITCH * SURF_H, SURF_PITCH, 100, 60, 20, 20, 0xA0);
    comp_msg_init(&m, COMP_MSG_COMMIT);
    m.window = window;
    m.buffer = 1;
    m.damage_count = 1;
    m.damage[0][0] = 100;
    m.damage[0][1] = 60;
    m.damage[0][2] = 20;
    m.damage[0][3] = 20;
    if (comp_send(wr, &m) != 1) {
        printf("surftest: commit 1 failed\n");
        return 1;
    }
    /* The previous front buffer is released once the new one is displayed. */
    if (expect_msg(rd, COMP_MSG_RELEASE, &m) != 0 || m.buffer != 0) {
        printf("surftest: release for buffer 0 missing\n");
        return 1;
    }
    printf("surftest: presented buffer 1 damage\n");
    zx_sleep(80); /* hold the frame so the harness can capture it */

    /* The display is owned by the compositor: a client must not get it. */
    zx_display_info_t di;
    const long arc = zx_display(ZX_DISPLAY_ACQUIRE, &di);
    if (arc != -ZX_EBUSY) {
        failures++;
        printf("surftest: acquire while owned returned %ld (expected EBUSY)\n", arc);
    } else {
        printf("surftest: acquire while owned -> EBUSY\n");
    }

    if (abort_mode) {
        printf("surftest: aborting\n");
        zx_exit(3); /* no destroy, no shutdown: the compositor must recover */
    }

    /* Invalid damage must be rejected by the compositor. */
    comp_msg_init(&m, COMP_MSG_COMMIT);
    m.window = window;
    m.buffer = 0;
    m.damage_count = 1;
    m.damage[0][0] = 0;
    m.damage[0][1] = 0;
    m.damage[0][2] = SURF_W + 10;
    m.damage[0][3] = 10;
    if (comp_send(wr, &m) != 1 || comp_recv(rd, &m) != 1 || m.type != COMP_MSG_ERROR) {
        failures++;
        printf("surftest: invalid damage was not rejected\n");
    } else {
        printf("surftest: invalid damage rejected\n");
    }

    comp_msg_init(&m, COMP_MSG_DESTROY);
    m.window = window;
    if (comp_send(wr, &m) != 1 || expect_msg(rd, COMP_MSG_DESTROYED, &m) != 0) {
        failures++;
        printf("surftest: destroy failed\n");
    }
    comp_msg_init(&m, COMP_MSG_SHUTDOWN);
    (void)comp_send(wr, &m);

    (void)zx_close(wr);
    (void)zx_close(rd);

    zx_u64 status = 0;
    if (zx_wait(cpid, &status) != cpid) {
        failures++;
        printf("surftest: compositor wait failed\n");
    }

    printf("surftest: %s\n", failures == 0 ? "all checks passed" : "FAILURES");
    return failures == 0 ? 0 : 1;
}
