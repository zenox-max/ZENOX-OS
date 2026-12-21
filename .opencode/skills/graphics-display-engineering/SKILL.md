---
name: graphics-display-engineering
description: ZenoxOS display and rendering engineering. Covers the UEFI GOP framebuffer handover, pixel formats and stride, font rendering, double buffering, damage tracking, compositor concepts, GPU drivers and HiDPI. Use when changing src/gfx.c or src/console.c, building the desktop compositor, or debugging visual output.
---

# ZenoxOS Graphics and Display Engineering

The display stack starts with a UEFI GOP framebuffer and must evolve into a
composited desktop without ever blocking the kernel or wasting CPU on idle
repaints.

## Current implementation (M7.1 complete, verified)

- `src/fb.c/.h`: framebuffer manager - validated geometry and pitch, the single
  pack/unpack implementation, bounds-checked access, bounded damage tracking,
  region copy and presentation.
- `src/gfx.c/.h`: context renderer (pixel/fill delegate to fb; lines,
  outlines, blits, blending, glyphs) plus the default and live contexts and the
  PMM-backed back buffer (16 MiB budget, direct-framebuffer fallback).
- `src/terminal.c/.h`: terminal state machine (cursor, wrap, scroll,
  attributes) behind a backend vtable - no framebuffer access.
- `src/console_backend.c/.h`: framebuffer rendering backend (cells, cursor,
  clears, scrolling, status bars, presentation, direct panic mode).
- `src/console.c/.h`: policy - geometry, palette, serial mirroring, public API.
- `src/gfx_bench.c/.h`: validated benchmarks behind the `gfxbench` command.
- Formats are named by memory byte order: RGB = R,G,B,X; BGR = B,G,R,X; MASK
  from validated channel masks.
- Details: `docs/graphics.md`.

## Current implementation (M7.2.2: pointer overlay)

- The pointer is an overlay on the final image: an 8x12 bitmap sprite drawn
  with the context renderer on the live framebuffer, with exact background
  save/restore.
- Presentation hooks keep it coherent: `before` adds the pointer rectangle to
  the back buffer's damage (the console repaints underneath), `after` re-saves
  and redraws the sprite. Never restore a saved background across a present.
- A kernel worker redraws out of IRQ context; short interrupt-disabled
  sections only. Single-CPU assumptions are documented.

## Engineering responsibilities

- Consume the GOP framebuffer correctly: base, size, width, height, stride and
  pixel format (RGB, BGR, bitmask).
- Provide 2D primitives: fill, blit, clipping, alpha blending, glyph rendering.
- Own the font pipeline (8x16 bitmap today; scalable fonts later).
- Build the compositor: surfaces, scene graph, damage tracking, vsync strategy.
- Define the display protocol between the compositor and applications.
- Support multiple monitors, modes, scaling and color management later.
- Keep software rendering fast and add GPU acceleration where available.

## When this skill activates

- Changes to `src/gfx.c`, `src/gfx.h`, `src/console.c` or the font.
- Screenshot/render test failures or wrong colors.
- New display drivers, virtio-gpu or real GPU work.
- Desktop compositor, animations, scaling or multi-monitor features.

## Required technical knowledge

- Framebuffer memory as MMIO: `volatile` access, write combining, cache
  attributes, no assumption of vsync.
- Pixel formats: 32-bit XRGB/BGRX, bitmask layouts, channel shifts and widths,
  endianness, stride vs width.
- Rasterization: clipping, blending, integer overflow in `x + w`, dirty rects.
- Font rendering: bitmap glyphs, coverage, antialiasing, subpixel later.
- Compositing: back buffers, damage regions, occlusion, layer ordering.
- GPU architecture basics: command submission, VRAM, fences, DMA-BUF, virtio-gpu,
  KMS/DRM concepts, EDID and mode setting.
- HiDPI scaling, accessibility contrast and color vision deficiencies.

## Recommended workflow

1. Verify the framebuffer description from firmware before drawing anything.
2. Implement a tiny test pattern and capture it with QEMU `screendump`.
3. Add primitives with clipping tests at the edges and with negative offsets.
4. Benchmark fill rate and text rendering before adding layers.
5. Introduce double buffering and damage tracking before animations.
6. For the desktop, define the surface protocol first, then the compositor.

## Implementation standards

- Always honor `stride`; never index as `width`.
- Pack colors per the detected format; keep a single conversion function.
- Clamp all rectangles; never write outside the framebuffer.
- A RAM-backed test context must satisfy `size >= pitch * height`: a buffer of
  `width * height * bpp` is too small whenever pitch exceeds width * bpp.
- Derive test expectations from the documented memory order (for RGB, blue is
  at byte 2), not from intuition.
- Record damage at the level that actually writes the pixels: a primitive that
  bypasses the framebuffer helpers must call the damage tracker itself.
- Do not keep a `const fb_t *` from `gfx_context()` across a back-buffer
  switch: the default context struct is reused. Capture the base address.
- Allocate a back buffer only after the PMM is initialized, seed it with the
  current screen, and always keep a direct-to-live path for panics.
- Keep terminal state (cursor, wrap, scroll policy) free of framebuffer
  calls: it talks to a backend vtable. The backend owns glyph placement,
  framing, cursor presentation and chrome; a policy layer owns geometry and
  serial.
- Set the terminal background attribute explicitly after init: it defaults to
  black, not to the console palette background.
- Benchmark before optimizing and keep only what a paired measurement proves:
  take the minimum of several repetitions, prefer an A/B baseline measured in
  the same boot, and never trade validation for speed. Report rejected
  optimizations too.
- Avoid per-pixel function calls in hot loops; batch spans.
- Never draw from interrupt context.
- Keep a clean framebuffer-only text path for early boot and panic output.
- Provide deterministic output for screenshot comparisons.
- Free or reuse surfaces; cap VRAM allocations.

## Testing and verification

- QEMU `-vga std` plus `screendump` to PPM/PNG; compare against golden images
  where practical.
- Test all pixel formats available from OVMF.
- Test 800x600, 1280x720, 1920x1080 and a non-16:9 mode.
- Edge tests: draw at negative coordinates, beyond the screen, zero size.
- Text test: every printable glyph, mixed colors, scrolling at the bottom row.
- Performance: measure fill rate and full-screen redraw time.
- Memory: back-buffer size and leak checks across mode changes.

## Common engineering mistakes

- Assuming stride equals width.
- Swapping R and B for BGR framebuffers.
- Integer overflow or missing clipping when computing rectangles.
- Forgetting to clear the back buffer, leaving trails.
- Keeping a GOP protocol pointer after `ExitBootServices` (the framebuffer
  memory remains valid, the protocol does not).
- Hard-coding a resolution or pixel format.
- Repainting the whole screen at 60 Hz while idle.
- Using floating point in the kernel graphics path without enabling it.
- Blocking the shell or compositor on a slow blit.

## Security and performance considerations

- Validate firmware-provided geometry; a malicious GOP could point anywhere.
- Never expose kernel memory through a display buffer.
- Damage tracking and lazy animation cut CPU and power use.
- Use write-combining for the framebuffer when the mapping allows it.
- Provide a low-resource mode that disables effects and reduces the frame rate.
- Consider color-blind-safe palettes and adjustable contrast.

## Integration with other ZenoxOS components

- `uefi-boot-development` - GOP mode selection and handoff.
- `device-driver-development` - GPU, framebuffer and input devices.
- `desktop-environment-development` - compositor consumers.
- `universal-customization-engine` - theme tokens, wallpapers, icons.
- `low-resource-optimization` - frame cost and power budget.
- `qemu-kernel-testing` - screenshot automation.

## Documentation requirements

- Document supported pixel formats and modes.
- Keep a rendering pipeline diagram: surfaces to scanout.
- Record performance numbers per primitive and per resolution.
- Document the display protocol used by applications.
