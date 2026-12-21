#include "display.h"
#include "gfx.h"
#include "fb.h"
#include "process.h"
#include "uaccess.h"
#include "io.h"
#include "string.h"

/*
 * User-space display output: one exclusive owner, bounded validated
 * presentation into the live framebuffer context.
 *
 * Ownership is by pid. ZenoxOS pids are monotonic and never reused, so a
 * stale owner id cannot be confused with a new process; liveness is checked
 * against the process table when a new owner wants the display.
 */

static bool     g_owned;
static uint32_t g_owner_pid;

static bool owner_alive(void)
{
    if (!g_owned) {
        return false;
    }
    for (uint32_t i = 0; i < PROCESS_MAX; i++) {
        const process_t *p = process_at(i);
        if (p->state != PROCESS_UNUSED && p->pid == g_owner_pid) {
            return true;
        }
    }
    return false;
}

void display_init(void)
{
    g_owned = false;
    g_owner_pid = 0;
}

static void fill_info(uint32_t caller_pid, display_info_t *out)
{
    const fb_t *live = gfx_live_context();
    memset(out, 0, sizeof(*out));
    out->width = live->width;
    out->height = live->height;
    out->pitch = live->pitch;
    out->bpp = live->bpp;
    out->format = (uint32_t)live->format;
    out->red_mask = live->red_mask;
    out->green_mask = live->green_mask;
    out->blue_mask = live->blue_mask;
    out->owned = (g_owned && g_owner_pid == caller_pid) ? 1u : 0u;
}

int display_info(uint32_t caller_pid, display_info_t *out)
{
    if (out == NULL || !gfx_live_context()->valid) {
        return DISPLAY_EINVAL;
    }
    fill_info(caller_pid, out);
    return DISPLAY_OK;
}

int display_acquire(uint32_t caller_pid, display_info_t *out)
{
    const uint64_t flags = irq_save();
    if (g_owned && g_owner_pid != caller_pid && owner_alive()) {
        irq_restore(flags);
        return DISPLAY_EBUSY;
    }
    g_owned = true;
    g_owner_pid = caller_pid;
    irq_restore(flags);
    fill_info(caller_pid, out);
    return DISPLAY_OK;
}

int display_release(uint32_t caller_pid)
{
    const uint64_t flags = irq_save();
    if (!g_owned || g_owner_pid != caller_pid) {
        irq_restore(flags);
        return DISPLAY_EPERM;
    }
    g_owned = false;
    irq_restore(flags);
    return DISPLAY_OK;
}

int display_present(uint32_t caller_pid, uint64_t src, uint32_t pitch, uint32_t format,
                    int32_t x, int32_t y, int32_t w, int32_t h)
{
    static uint8_t row[DISPLAY_ROW_MAX];

    if (!g_owned || g_owner_pid != caller_pid) {
        return DISPLAY_EPERM;
    }
    const fb_t *live = gfx_live_context();
    if (!live->valid || src == 0 || w <= 0 || h <= 0 || x < 0 || y < 0) {
        return DISPLAY_EINVAL;
    }
    if ((int64_t)x + w > (int64_t)live->width || (int64_t)y + h > (int64_t)live->height) {
        return DISPLAY_EINVAL;
    }
    if (format != (uint32_t)live->format) {
        return DISPLAY_EINVAL; /* the source must match the display format */
    }
    const uint32_t row_bytes = (uint32_t)w * live->bpp;
    if (pitch < row_bytes || row_bytes > DISPLAY_ROW_MAX) {
        return DISPLAY_EINVAL;
    }

    for (int32_t r = 0; r < h; r++) {
        const uint64_t src_row = src + (uint64_t)r * pitch;
        if (!copy_from_user(row, src_row, row_bytes)) {
            return DISPLAY_EINVAL; /* unwritable/unreadable user range */
        }
        memcpy(live->base + (uint64_t)(y + r) * live->pitch + (uint64_t)x * live->bpp,
               row, row_bytes);
    }
    /* The live image changed under the pointer overlay: refresh it. */
    gfx_live_modified();
    return DISPLAY_OK;
}
