#pragma once
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Rendering benchmarks. They run on RAM-backed framebuffer contexts and
 * validate their output; timing uses the boot-calibrated TSC.
 */
#define GFX_BENCH_MAX 16

typedef struct {
    const char *name;
    uint32_t iterations;
    uint64_t cycles;   /* best of several repetitions */
    uint64_t units;    /* pixels or bytes processed in total */
    bool     pixels;   /* units is a pixel count (else bytes) */
    bool     valid;    /* the operation's output was verified */
} gfx_bench_result_t;

/* Runs the suite into out (at most max entries). scale divides the iteration
 * counts (1 = full, 4 = quick). Returns the entry count and stores the TSC
 * frequency in kHz (0 when the TSC was not calibrated). */
uint32_t gfx_bench_run(gfx_bench_result_t *out, uint32_t max, uint32_t scale,
                       uint64_t *tsc_khz_out);

/* Pure conversions for reporting; both return 0 when tsc_khz is 0. */
uint64_t gfx_bench_ns_per_op(uint64_t cycles, uint32_t iterations, uint64_t tsc_khz);
uint64_t gfx_bench_mib_per_s(uint64_t bytes, uint64_t cycles, uint64_t tsc_khz);

#ifdef __cplusplus
}
#endif
