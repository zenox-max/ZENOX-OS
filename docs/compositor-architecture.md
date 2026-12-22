# ZenoxOS Windowing and Compositor Architecture

Status: M7.3.0 audit, updated by M7.3.1. The kernel mechanisms proposed in
section 4.9 - shared memory (`SYS_SHM = 23`) and display output
(`SYS_DISPLAY = 24`) - are now **implemented and tested** (see
`docs/shared-memory-display.md`). The compositor, window manager and protocols
remain **proposed**, except that the first compositor and its protocol now exist: single surface
(M7.3.2) and bounded multi-window composition with z-order (M7.3.3). See
`docs/compositor-protocol.md`.

## 1. Purpose

Define the smallest practical architecture for a native windowing system and
compositor on ZenoxOS, with proper isolation, bounded memory use and a
desktop identity of its own. The audit is based on the source tree at
`6a6bd6b`, not on earlier plans.

## 2. What exists today (verified in source)

| Area | State |
|---|---|
| Framebuffer | `fb_t` manager over the GOP linear framebuffer (1280x720, 32-bpp BGR, pitch 5120), MMIO identity-mapped RW/NX |
| Rendering | `gfx_ctx_*` pixel, fill, h/v/arbitrary lines, outline, glyph, scroll, blit, alpha blend over any `fb_t` |
| Double buffering | One PMM-backed back buffer (3.52 MiB at 720p, 16 MiB budget), damage list of 16 merged rects, damage-only presentation to the live framebuffer |
| Terminal | `terminal_t` grid state + `con_backend_t` framebuffer backend + `console.c` policy |
| Input | PS/2 keyboard and mouse, unified 64-entry event ring, `SYS_INPUT` (non-blocking), kernel pointer overlay with background save/restore |
| Processes | Private PML4 per process, ring 3, user window at 64 TiB (1 TiB), 8 process slots, 16 threads |
| IPC | Anonymous pipes (8 x 4 KiB), `dup2`, spawn-time stdio |
| Syscalls | 0-22: process, file, memory-adjacent, `spawn/wait/proclist/pipe/dup2/input` |
| Storage | virtio-blk, GPT/MBR, VFS, FAT12/16/32 read/write |

**What does not exist:** shared memory, `mmap`, user-accessible display
output, a display server, surfaces, windows, a compositor, signals, sockets,
message queues, dynamic linking.

## 3. Readiness findings

Ready foundations:

- The kernel back buffer, damage list and presentation are exactly the
  primitives a compositor needs for its own composition buffer.
- The context renderer can already target arbitrary `fb_t` buffers, so the
  compositor can be tested against RAM-backed surfaces.
- Ring-3 processes, private address spaces, preemptive threads, wait queues
  and pipes are sufficient inter-process building blocks.
- `SYS_INPUT` gives user space keyboard and pointer events.

Blockers for a multi-window system:

1. **No shared memory.** Applications cannot hand pixel buffers to a
   compositor. Copying frames through pipes would move megabytes per frame
   through two kernel copies; shared mappings cost zero copies.
2. **No user-space display output.** The framebuffer is kernel-only; a
   user-space compositor needs a validated way to put pixels on screen.
3. **No display geometry in the user ABI.** `SYS_INFO` exposes kernel
   version, memory, CPU count, tick rate, uptime and page size, but not
   screen width/height/format.
4. No window/surface protocol (expected - it is the thing to design).

## 4. Architecture recommendation

### 4.1 Kernel space or user space?

**User space.** A compositor is policy (z-order, focus, decorations,
damage combination) and a large attack surface (it consumes arbitrary
application geometry). The kernel keeps only mechanism: framebuffer, shared
memory, a validated present call, and input. Kernel space would also tie
visual changes to kernel releases and risk the panic path.

### 4.2 Do applications own their surfaces?

**Yes.** Each application owns one or more pixel buffers for its window(s)
and draws into them directly. The compositor owns window metadata (position,
size, z-order, visibility, focus) and reads application buffers only for
composition. This keeps per-pixel work out of the kernel and out of the
compositor's critical path for drawing.

### 4.3 How applications talk to the compositor

A small framed protocol over the existing pipes (fixed-size messages with
an opcode, window id, dimensions and a bounded damage list):

- app -> compositor: `CREATE_SURFACE`, `COMMIT(damage)`, `DESTROY`,
  `SET_TITLE`.
- compositor -> app: `CONFIGURE(x,y,w,h,focus)`, `BUFFER_RELEASED`,
  `KEY/E15` input events, `CLOSE_REQUEST`.

Pipes are byte streams, so the protocol defines strict message sizes and the
compositor validates every field (ids, dimensions, damage rectangles) before
use. A dedicated message-queue syscall is not justified yet; pipes already
exist and carry this volume easily.

### 4.4 Buffer allocation and release

- A shared-memory object is a refcounted set of PMM pages (bounded size,
  e.g. 8 MiB per object) with two mappings at most (app and compositor).
- The app requests a surface; the compositor (or the app) creates the shm
  object and both map it. The app draws, sends `COMMIT`, and waits for
  `BUFFER_RELEASED` before reusing it (double buffering: two objects per
  window).
- On window destroy or process exit the mappings vanish and the refcount
  returns the pages to the PMM.

### 4.5 Damage communication

The app attaches a bounded list (for example up to 8 rectangles) to each
commit. The compositor clips them to the window, translates them to screen
coordinates, merges them with layout damage (moves, z-order changes, focus
redraws, cursor) and composes only those regions into its own back buffer,
then presents the merged damage. The existing `fb_damage_add` merge logic is
reused.

### 4.6 Pointer rendering

The kernel pointer overlay stays as the *system* cursor for now: it draws
over the final image and is already coherent with presentation. The
compositor knows the pointer position from `SYS_INPUT` and uses it for hit
testing. When cursor theming arrives, the compositor can take over cursor
drawing and the kernel overlay can be disabled - a documented follow-up, not
a dependency.

### 4.7 Keyboard focus and pointer routing

The compositor is the focus authority: it hit-tests the pointer, tracks the
active window, and delivers key/button events only to that window's event
pipe. Applications never read `SYS_INPUT` directly, so one window cannot
observe another's input. While the compositor runs, the shell is blocked in
`wait` (the existing foreground-process pattern), so keystrokes are not
duplicated to the text shell.

### 4.8 Are the scheduler and IPC sufficient?

Yes for the first compositor: preemptive threads, blocking wait queues and
pipes cover the app <-> compositor message flow. Missing pieces are
conveniences (`poll` to wait on several descriptors at once), not blockers;
applications can use one event pipe each.

### 4.9 Additional syscalls

Two kernel additions, kept minimal:

| Nr | Name | Purpose |
|---|---|---|
| 23 | `shm` | create (`id == 0`, size) or map an existing shared object, returns a user address; refcounted, freed when unmapped |
| 24 | `display` | query geometry (or via `SYS_INFO` fields) and present a validated user rectangle to the framebuffer |

`SYS_INFO` gains display fields (width, height, format) so no extra call is
needed for geometry. Everything else uses existing calls.

### 4.10 Is shared memory necessary?

Yes. A frame is megabytes; pipes would require two copies and thousands of
64 KiB-bounded transfers per frame. Shared memory is the *smallest*
mechanism that removes the copies: two page-table mappings of the same
physical pages, with the existing PMM and paging code. A per-window kernel
surface with draw syscalls would push per-pixel work into the kernel; a
command-buffer protocol would be a larger, speculative design.

## 5. Security and isolation

- All application-provided dimensions, ids and damage rectangles are
  validated and clipped by the compositor and by the kernel present path.
- Shared objects are refcounted and bounded; a process can only map objects
  whose id it was given over its own pipe (no global discovery).
- Surfaces are private mappings; no process can read another's buffer
  unless it is handed the id.
- The kernel present call validates the source range as user-writable and
  bounds the rectangle against the display.
- Window destruction and commits are serialized through the compositor
  (single message stream per app), avoiding render/destroy races.
- Rendering stays in ring 3 with interrupts enabled; the kernel does not
  hold locks during composition.

## 6. Resource estimates

Measured today (QEMU/OVMF): kernel image 286,720 bytes; ISO 643,072 bytes;
back buffer 900 pages (3.52 MiB at 1280x720); input ring 2.3 KiB; benchmark
statics ~260 KiB.

Estimates (assumptions stated, **not measured**):

| Item | Assumption | Estimate |
|---|---|---|
| Surface buffer | 800x600, 32-bpp | 1.83 MiB |
| Double-buffered window | 2 buffers | 3.67 MiB |
| Four such windows | 8 buffers | ~14.7 MiB |
| Compositor composition buffer | 1280x720 full back buffer | 3.52 MiB |
| Compositor code + heap | conservative | ~0.5 MiB |
| Total example desktop | compositor + 4 windows | ~19 MiB |

At the 2 GB target this is comfortable. Kernel growth for `shm` + `display`
is expected to be a few KiB; the compositor and protocol library are user
binaries on the FAT volume.

CPU: measured renderer throughput (QEMU/TCG, M7.1.5) is ~488 MiB/s for blits
but only ~16 MiB/s for per-pixel alpha blending. A full-screen alpha composite
would therefore be too slow; the recommended design composes only damaged
regions and uses opaque window copies where possible, reserving alpha for
small decoration/shadow areas. These are emulator measurements - real
hardware has not been tested.

## 7. Desktop layering and visual identity

```
kernel graphics infrastructure   fb, gfx, shm, display, input
        |
compositor                       surfaces, composition, damage, presentation
        |
window manager                   position, z-order, focus, decorations
        |
desktop shell                    taskbar, launcher, panels, notifications
        |
application framework            UI toolkit, compositor protocol client
        |
theme and appearance services    design tokens, styles
        |
boot presentation                System Awakening (separate from themes)
```

ZenoxOS keeps its **own desktop identity**. A Nothing-inspired look is an
optional style that must be supported seamlessly - never the primary
identity and never a dependency of the kernel, framebuffer manager or
drivers. Additional styles must work without breaking application
compatibility, and customization is centralized in the appearance service.

## 8. System Awakening boot presentation (roadmap only)

A future boot experience, separate from the desktop theme engine:

- deep black background `#050505`;
- the exact wordmark `ZENOX OS` - no extra letter emblem or complicated
  generated-looking logo;
- geometric light animation with restrained dark-red illumination;
- a Nothing-inspired segmented progress indicator;
- four functional information panels showing **actual** initialization
  status, never fabricated progress;
- rendered natively through the framebuffer, not a prerecorded video;
- a smooth transition into the desktop;
- a static fallback and reduced-motion support;
- no unnecessary boot delay and no large animation assets.

Not implemented in M7.3.0.

## 9. Recommended implementation sequence

1. **M7.3.1 - shared memory and display output**: `SYS_SHM` (create/map,
   refcounted, bounded), `SYS_DISPLAY` present + geometry, kernel tests on
   RAM-backed contexts, a ring-3 test mapping one object into two processes.
2. **M7.3.2 - compositor core**: user-space compositor with a single
   full-screen surface from the app, damage-limited composition, present via
   `SYS_DISPLAY`; protocol over pipes.
3. **M7.3.3 - multiple windows**: window table, z-order, clipping, per-window
   damage, double buffering and buffer-release acks.
4. **M7.3.4 - input routing and focus**: hit testing, focus, event delivery,
   close requests, pointer coexistence.
5. **M7.3.5 - window decorations and desktop shell**: title bars, taskbar,
   launcher; then the appearance service.

Each step is independently testable in QEMU and keeps the existing matrix
green.

## 10. Identified blockers

1. Shared memory (`SYS_SHM`) - required.
2. User-space display output (`SYS_DISPLAY`) - required.
3. Display geometry in the user ABI - small addition.
4. No `poll`/multi-wait - a convenience, not a blocker.
5. Single CPU - composition runs on the BSP; acceptable.

## 11. Known limitations of the current foundation

- One 16-rectangle damage list per context; a compositor with many windows
  may overflow into full-screen presents (correct but slower).
- Alpha blending is expensive under QEMU/TCG.
- The VFS is not reentrant across processes (compositor and apps doing I/O
  concurrently need care).
- User-pointer validation has a documented TOCTOU window.
- No `mmap`/demand paging: shared objects are fixed-size up front.
