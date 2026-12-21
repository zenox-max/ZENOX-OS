#pragma once
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * User-space display output.
 *
 * Exactly one process owns the display at a time (an exclusive capability
 * acquired explicitly and released on exit). The owner may present bounded
 * image regions through the existing live framebuffer context - never raw
 * framebuffer access.
 */
#define DISPLAY_OK    0
#define DISPLAY_EPERM (-1) /* caller does not own the display */
#define DISPLAY_EBUSY (-2) /* display owned by a live process */
#define DISPLAY_EINVAL (-3)

#define DISPLAY_ROW_MAX 8192u /* bytes per bounced source row */

typedef struct {
    uint32_t width;
    uint32_t height;
    uint32_t pitch; /* bytes per scan line of the framebuffer */
    uint32_t bpp;
    uint32_t format;
    uint32_t red_mask;
    uint32_t green_mask;
    uint32_t blue_mask;
    uint32_t owned; /* 1 when the caller currently owns the display */
} display_info_t;

void display_init(void);
int  display_info(uint32_t caller_pid, display_info_t *out);
int  display_acquire(uint32_t caller_pid, display_info_t *out);
int  display_release(uint32_t caller_pid);
/* Copies a user-supplied region into the live framebuffer. The source format
 * must match the display format and the rectangle must be fully inside it. */
int  display_present(uint32_t caller_pid, uint64_t src, uint32_t pitch, uint32_t format,
                     int32_t x, int32_t y, int32_t w, int32_t h);

#ifdef __cplusplus
}
#endif
