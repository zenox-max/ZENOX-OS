#include "gfx_bench.h"
#include "gfx.h"
#include "fb.h"
#include "terminal.h"
#include "console_backend.h"
#include "console.h"
#include "io.h"
#include "timer.h"
#include "string.h"
#include "version.h"

/*
 * Rendering benchmarks over RAM-backed framebuffer contexts.
 *
 * Timing: rdtsc(), calibrated against the PIT at boot (timer_tsc_khz). The
 * TSC in this environment has 1-cycle resolution and is stable over the
 * millisecond-scale windows used here, so each operation is repeated and the
 * minimum cycle count is kept (least scheduling noise). Numbers are a guide
 * for relative cost, not a real-hardware guarantee.
 */

#define BW 256u
#define BH 128u
#define BPITCH (BW * 4u)
#define BBYTES (BPITCH * BH)
#define BENCH_SENTINEL 0x6B

static uint8_t g_bench_a[BBYTES + 128];
static uint8_t g_bench_b[BBYTES + 128];
static uint32_t g_live_saved[32 * 32];

static fb_t g_a;
static fb_t g_b;
static terminal_t g_bt;
static con_backend_t g_bc;
static uint32_t g_present_count;

static void bench_present(void *ctx)
{
    (void)ctx;
    g_present_count++;
}

typedef void (*bench_fn_t)(uint32_t iters);

static uint64_t measure(bench_fn_t fn, uint32_t iters)
{
    uint64_t best = ~0ull;
    for (int rep = 0; rep < 3; rep++) {
        const uint64_t t0 = rdtsc();
        fn(iters);
        const uint64_t dt = rdtsc() - t0;
        if (dt < best) {
            best = dt;
        }
    }
    return best;
}

static uint32_t ram_px(const fb_t *fb, int x, int y);

static bool glyph_cell_nonzero(const fb_t *fb, int x, int y)
{
    for (int r = 0; r < 16; r++) {
        for (int c = 0; c < 8; c++) {
            if (ram_px(fb, x + c, y + r) != 0) {
                return true;
            }
        }
    }
    return false;
}

static uint32_t ram_px(const fb_t *fb, int x, int y)
{
    uint32_t v = 0;
    memcpy(&v, fb->base + (uint64_t)y * fb->pitch + (uint64_t)x * 4u, 4);
    return v;
}

/* ---------------- benchmark bodies ---------------- */
static void bench_pixel(uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        (void)gfx_ctx_put_pixel(&g_a, (int)(i % BW), (int)((i / BW) % BH), 0x123456);
    }
}

static void bench_fill(uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        (void)gfx_ctx_fill_rect(&g_a, 32, 16, 64, 64, 0x00FF00);
    }
}

static void bench_hline(uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        (void)gfx_ctx_hline(&g_a, 0, (int)(i % BH), 128, 0xFFFFFF);
    }
}

static void bench_vline(uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        (void)gfx_ctx_vline(&g_a, (int)(i % BW), 0, 128, 0xFFFFFF);
    }
}

static void bench_line(uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        (void)gfx_ctx_line(&g_a, 0, 0, (int)BW - 1, (int)BH - 1, 0xFF0000);
    }
}

static void bench_outline(uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        (void)gfx_ctx_rect_outline(&g_a, 10, 10, 128, 64, 0x00FFFF);
    }
}

static void bench_blit(uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        (void)gfx_ctx_blit(&g_b, 64, 32, &g_a, 0, 0, 64, 64);
    }
}

static void bench_blend(uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        (void)gfx_ctx_blend_rect(&g_a, 32, 16, 64, 64, 0x808080, 128);
    }
}

static void bench_glyph(uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        (void)gfx_ctx_draw_glyph(&g_a, (int)((i % 32u) * 8u), (int)(((i / 32u) % (BH / 16u)) * 16u),
                                (uint8_t)('A' + (i % 26u)), 0xFFFFFF, 0);
    }
}

static void bench_terminal(uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        terminal_putc(&g_bt, (char)('a' + (i % 26u)));
    }
}

static void bench_present_partial(uint32_t n)
{
    fb_damage_enable(&g_a, true);
    for (uint32_t i = 0; i < n; i++) {
        fb_damage_add(&g_a, 64, 32, 64, 64);
        (void)fb_present(&g_b, &g_a);
    }
}

static void bench_present_full(uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        (void)fb_present(&g_b, &g_a);
    }
}

static void bench_damage_merge(uint32_t n)
{
    fb_damage_enable(&g_a, true);
    for (uint32_t i = 0; i < n; i++) {
        /* all rectangles touch, so the list merges into one region */
        fb_damage_add(&g_a, 16 + (int)(i % 8), 16 + (int)(i % 8), 4, 4);
    }
}

static void bench_damage_overflow(uint32_t n)
{
    fb_damage_enable(&g_a, true);
    for (uint32_t i = 0; i < n; i++) {
        fb_damage_add(&g_a, (int)((i * 5) % 240), (int)((i * 3) % 120), 1, 1);
    }
}

/* Writes into the live framebuffer with the pixels saved and restored, so the
 * displayed content is left unchanged. */
static void bench_live_fill(uint32_t n)
{
    fb_t *live = (fb_t *)gfx_live_context();
    if (!live->valid) {
        return;
    }
    /* Save the 32x32 region, measure MMIO fills, then restore the content. */
    for (int y = 0; y < 32; y++) {
        memcpy(&g_live_saved[y * 32], live->base + (uint64_t)y * live->pitch, 128);
    }
    for (uint32_t i = 0; i < n; i++) {
        (void)gfx_ctx_fill_rect(live, 0, 0, 32, 32, (i & 1u) ? 0x204060u : 0x102030u);
    }
    for (int y = 0; y < 32; y++) {
        memcpy(live->base + (uint64_t)y * live->pitch, &g_live_saved[y * 32], 128);
    }
}

uint64_t gfx_bench_ns_per_op(uint64_t cycles, uint32_t iterations, uint64_t tsc_khz)
{
    if (tsc_khz == 0 || iterations == 0) {
        return 0;
    }
    return cycles * 1000000ull / ((uint64_t)tsc_khz * iterations);
}

uint64_t gfx_bench_mib_per_s(uint64_t bytes, uint64_t cycles, uint64_t tsc_khz)
{
    if (tsc_khz == 0 || cycles == 0 || bytes == 0) {
        return 0;
    }
    /* MiB/s = bytes * khz * 125 / (cycles * 131072); guarded 64-bit math. */
    if (bytes > (~0ull / 125u) / tsc_khz || cycles > (~0ull / 131072u)) {
        return 0;
    }
    const uint64_t num = bytes * tsc_khz * 125u;
    const uint64_t den = cycles * 131072u;
    return den ? num / den : 0;
}

uint32_t gfx_bench_run(gfx_bench_result_t *out, uint32_t max, uint32_t scale,
                       uint64_t *tsc_khz_out)
{
    if (tsc_khz_out != NULL) {
        *tsc_khz_out = timer_tsc_khz();
    }
    if (out == NULL || max == 0) {
        return 0;
    }
    if (scale == 0) {
        scale = 1;
    }

    memset(g_bench_a, BENCH_SENTINEL, sizeof(g_bench_a));
    memset(g_bench_b, BENCH_SENTINEL, sizeof(g_bench_b));
    memset(g_bench_a + 64, 0, BBYTES);
    memset(g_bench_b + 64, 0, BBYTES);
    (void)fb_init_ram(&g_a, g_bench_a + 64, BBYTES, BW, BH, BPITCH, FB_FORMAT_RGB, 0, 0, 0);
    (void)fb_init_ram(&g_b, g_bench_b + 64, BBYTES, BW, BH, BPITCH, FB_FORMAT_RGB, 0, 0, 0);
    con_backend_init(&g_bc, &g_a, &g_a, 0, 0, (int)(BW / 8u), (int)(BH / 16u), 0, 0, bench_present);
    terminal_init(&g_bt, &g_con_backend_ops, &g_bc, (int)(BW / 8u), (int)(BH / 16u));
    terminal_set_color(&g_bt, 0xFFFFFF);
    terminal_set_background(&g_bt, ZX_COLOR_BG);
    g_present_count = 0;

    uint32_t n = 0;
#define ENTRY(label, fn, base, unit, is_px, check, live_only)                          \
    do {                                                                               \
        if (n < max && !(live_only && scale > 1)) {                                     \
            uint32_t iters = (base) / scale;                                            \
            if (iters == 0) {                                                          \
                iters = 1;                                                             \
            }                                                                          \
            out[n].name = label;                                                       \
            out[n].iterations = iters;                                                  \
            out[n].cycles = measure(fn, iters);                                         \
            out[n].units = (uint64_t)iters * (unit);                                    \
            out[n].pixels = is_px;                                                     \
            out[n].valid = out[n].cycles != 0 && (check);                               \
            n++;                                                                       \
        }                                                                              \
    } while (0)

    ENTRY("pixel", bench_pixel, 8192, 1, true,
          ram_px(&g_a, (int)((iters - 1u) % BW), (int)(((iters - 1u) / BW) % BH)) == fb_pack(&g_a, 0x123456), false);
    ENTRY("fill 64x64", bench_fill, 128, 64 * 64, true,
          ram_px(&g_a, 32, 16) == fb_pack(&g_a, 0x00FF00), false);
    ENTRY("hline 128", bench_hline, 1024, 128, true,
          ram_px(&g_a, 0, (int)((iters - 1u) % BH)) == fb_pack(&g_a, 0xFFFFFF), false);
    ENTRY("vline 128", bench_vline, 1024, 128, true,
          ram_px(&g_a, (int)((iters - 1u) % BW), 0) == fb_pack(&g_a, 0xFFFFFF), false);
    ENTRY("line diag", bench_line, 512, 256, true,
          ram_px(&g_a, 0, 0) == fb_pack(&g_a, 0xFF0000) &&
          ram_px(&g_a, (int)BW - 1, (int)BH - 1) == fb_pack(&g_a, 0xFF0000), false);
    ENTRY("outline", bench_outline, 512, 2 * (128 + 64), true,
          ram_px(&g_a, 10, 10) == fb_pack(&g_a, 0x00FFFF) &&
          ram_px(&g_a, 10 + 127, 10) == fb_pack(&g_a, 0x00FFFF), false);
    ENTRY("blit 64x64", bench_blit, 256, 64 * 64, true,
          ram_px(&g_b, 64, 32) == ram_px(&g_a, 0, 0), false);
    ENTRY("blend 64x64", bench_blend, 64, 64 * 64, true,
          ram_px(&g_a, 32, 16) != 0, false);
    ENTRY("glyph", bench_glyph, 2048, 8 * 16, true,
          glyph_cell_nonzero(&g_a, (int)(((iters - 1u) % 32u) * 8u), (int)((((iters - 1u) / 32u) % (BH / 16u)) * 16u)), false);
    ENTRY("terminal", bench_terminal, 2048, 8 * 16, true,
          g_present_count > 0 && g_bt.cur_row >= 0, false);
    ENTRY("present part", bench_present_partial, 256, 64 * 64 * 4, false,
          ram_px(&g_b, 64, 32) == ram_px(&g_a, 64, 32) && (fb_damage_enable(&g_a, false), true), false);
    ENTRY("present full", bench_present_full, 64, BBYTES, false,
          ram_px(&g_b, 200, 100) == ram_px(&g_a, 200, 100), false);
    ENTRY("damage merge", bench_damage_merge, 2048, 1, true,
          g_a.damage_count <= 1 && !g_a.damage_overflow && (fb_damage_enable(&g_a, false), true), false);
    ENTRY("damage overflow", bench_damage_overflow, 128, 1, true,
          g_a.damage_overflow && (fb_damage_enable(&g_a, false), true), false);
    ENTRY("live fill 32", bench_live_fill, 32, 32 * 32, true, true, true);
#undef ENTRY

    /* Sentinels around both benchmark buffers. */
    bool sentinels = true;
    for (uint32_t i = 0; i < 64; i++) {
        if (g_bench_a[i] != BENCH_SENTINEL || g_bench_a[64 + BBYTES + i] != BENCH_SENTINEL ||
            g_bench_b[i] != BENCH_SENTINEL || g_bench_b[64 + BBYTES + i] != BENCH_SENTINEL) {
            sentinels = false;
            break;
        }
    }
    for (uint32_t i = 0; i < n; i++) {
        out[i].valid = out[i].valid && sentinels;
    }
    return n;
}
