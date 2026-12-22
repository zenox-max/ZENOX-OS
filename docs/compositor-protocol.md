# ZenoxOS Compositor Protocol v3 (multi-window + input routing)

Status: implemented through M7.3.4 by `user/compositor.c`
(`/COMPOSITOR.ELF`), `user/winclient.c` (`/WINCLIENT.ELF`) and
`user/surftest.c` (`/SURFTEST.ELF`); definitions in `user/comp.h`. v3 adds
`INPUT`, `FOCUS_GAINED` and `FOCUS_LOST`. `docs/compositor-architecture.md`
describes the long-term architecture; this document describes what exists.

## Roles and ownership

- **Client (application)**: owns its shared-memory surface (two pixel buffers),
  draws, commits damage, requests window operations, waits for buffer release
  acknowledgements.
- **Compositor**: owns the display capability, the window registry and z-order,
  the composition buffer, damage merging and presentation.
- **Kernel**: memory protection, shared mappings, input events, the validated
  framebuffer copy (`SYS_DISPLAY`).

Two launch arrangements exist:

| Mode | Channel |
|---|---|
| Single client (`COMPOSITOR.ELF`) | client spawns the compositor with stdin/stdout pipe ends (M7.3.2 arrangement) |
| Demo (`COMPOSITOR.ELF --demo CLIENT.ELF ...`) | the compositor spawns each client with its own pipe pair |

There is no service manager or named channel yet.

## Message ABI

`comp_msg_t` is a fixed 136-byte structure (static-asserted): `type, version,
size, window, buffer, event, shm_handle, x, y, w, h, pitch, format,
damage_count, damage[4][4], error`. v2 reuses the v1 padding for `event`, so
every other field keeps its v1 offset; the version field distinguishes them and
every receiver validates `type`, `version`, `size` and all fields.

Window ids are generation tagged: `(generation << 8) | slot` with slot 0..3 and
a monotonically increasing generation per slot, so a stale id can never refer
to a newly created window.

| Message | Direction | Fields |
|---|---|---|
| `HELLO` | client -> comp | version |
| `WELCOME` | comp -> client | display `x/y`, pitch `w`, `format` |
| `CREATE` | client -> comp | `shm_handle`, `w/h/pitch/format`, position `x/y` (negative = default bottom-right) |
| `CREATED` | comp -> client | `window`, position `x/y`, size `w/h` |
| `COMMIT` | client -> comp | `window`, `buffer`, `damage_count`, `damage[][]` |
| `RELEASE` | comp -> client | `window`, `buffer` may be reused |
| `MOVE` | client -> comp | `window`, new `x/y` |
| `RAISE` / `LOWER` | client -> comp | `window` |
| `SHOW` / `HIDE` | client -> comp | `window` |
| `ACK` | client -> comp | `window` (a non-commit operation is done) |
| `DESTROY` / `DESTROYED` | client/comp | `window` |
| `EVENT` | comp -> client | `event` code (scenario driver) |
| `INPUT` | comp -> client | routed input (see below) |
| `FOCUS_GAINED` / `FOCUS_LOST` | comp -> client | `window` gained/lost keyboard focus |
| `ERROR` | comp -> client | `error` |
| `SHUTDOWN` | client -> comp | `window` |

Error codes: `VERSION`, `STATE`, `INVALID`, `NOMEM`, `BUSY`, `DISPLAY`,
`LIMIT`.

## Window registry and capacity

`COMP_MAX_WINDOWS = 4` fixed-capacity entries. Each registered window holds:
generation-tagged id, owning client, shared-memory handle, mapped base/size,
width, height, pitch, format, position, visibility, z-order membership, front
buffer index. `CREATE` beyond the capacity is rejected with `ERROR(LIMIT)`;
there is no dynamic growth.

## Z-order

The compositor keeps an ordered array of registered windows, front (top)
first. `CREATE` inserts at the front, `RAISE` moves to the front, `LOWER` moves
to the back, `DESTROY` removes the entry. Every change damages the affected
window rectangle, forcing recomposition of that region.

## Input routing and focus (v3)

The compositor is the single consumer of the kernel input stream
(`SYS_INPUT`, one 36-byte event per key/pointer action):

- **Pointer movement** updates the tracked position and is sent as
  `INPUT { event = POINTER_MOVE }` to the topmost visible window under the
  pointer (`x, y` = window-local, `w, h` = global, `damage[0][0..1]` = dx/dy).
- **Button press** hit-tests, remembers the pressed window (the matching
  release goes there), focuses it (`FOCUS_LOST` to the old owner,
  `FOCUS_GAINED` to the new one, raised to the front) and sends
  `INPUT { event = BUTTON_DOWN }` with the button mask; the release sends
  `BUTTON_UP`.
- **Keyboard events** go only to the focused window as
  `INPUT { event = KEY_DOWN/KEY_UP, buffer = key code }`. Key codes are the
  kernel's translated characters (`ASCII`) or special codes (`KEY_*`); they are
  not raw scan codes and there is no layout engine.
- Coordinates are window-local for interaction and global for reference;
  window rectangles are intersected with the screen, and hidden or destroyed
  windows are never targets.
- **Focus policy**: click to focus (raises); a hidden or destroyed focused
  window loses focus and the topmost visible window becomes focused
  (deterministic fallback); with no window left, keyboard events are dropped.
- Events are queued in order on each client's pipe. A blocked client applies
  backpressure to the compositor only through the bounded pipe buffer; no
  unbounded buffering exists.
- Clients cannot forge kernel input: `INPUT` and `FOCUS_*` originate only in
  the compositor, and messages from clients carry their own window id, which
  the compositor validates.

## Composition algorithm

The compositor owns a full-screen composition buffer (a shared-memory object of
`width * height * 4` bytes, the same format as the display). For each damaged
rectangle:

1. Fill the rectangle with the background (black).
2. Walk the z-order from back to front; for each visible window with a front
   buffer, intersect its rectangle with the damage rectangle, clip to screen
   bounds and copy the corresponding source rows into the composition buffer.
3. Present the rectangle from the composition buffer through
   `SYS_DISPLAY_PRESENT`.

Opaque copies only - no alpha blending, shadows or effects. A window without a
committed buffer is skipped, so a lower window shows through correctly.
Because the region is always rebuilt from the background plus every window
below it, moving or destroying the top window restores the previously covered
content exactly.

## Damage

Bounded list (8 rectangles) per presentation, merged into bounding boxes on
contact. Sources of damage: commits (client rectangles translated to screen),
window creation, move (old and new rectangle), raise/lower, show/hide and
destroy/crash. Capacity overflow degrades to one full-screen recomposition.
Damage is only cleared for regions actually presented.

## Buffer lifecycle

Each window has at most one *front* (held) buffer:

| State | Meaning |
|---|---|
| `FREE` | the client may draw into it |
| `HELD` | committed and displayed; must not be written |

On `COMMIT(b)` the compositor composes `b`, and on success sends `RELEASE` for
the *previous* front (if any) and makes `b` the front. A client therefore gets a release only after its next commit; with two buffers it always has one free. Every accepted commit ends in exactly one of: presented + release for the displaced buffer, an `ERROR`, or client disconnection cleanup. Releases for a buffer that is not the previous front cannot occur (single front per window).

**Limitation:** shared memory is writable by both sides. The protocol's discipline is not kernel-enforced memory protection - a malicious client can write a held buffer. This is documented, not claimed away.

## Lifecycle

| Event | Result |
|---|---|
| Client crash / pipe EOF | compositor unregisters the window, unmaps its surface, damages its rectangle, flushes |
| `DESTROY` | `DESTROYED` sent, window removed, surface unmapped, damage flushed |
| Capacity reached | `ERROR(LIMIT)`, nothing registered |
| Mapping failure | `ERROR(INVALID/NOMEM)`, nothing registered |
| Compositor exit | all surfaces unmapped, composition buffer released, display released |

## Demo scenario (`--demo`)

The compositor spawns the clients and drives a scripted scenario (one phase at
a time); each phase prints `compositor: phase N <name> ready` and waits for a
`go` line on the console so a harness can verify pixels deterministically.
Phases: three windows created in z-order, a fourth window, a fifth client
rejected by the capacity limit, raise A, lower C, hide C, show + move C,
destroy B, crash A, destroy D, destroy C.

## Current limitations

- No pointer capture, drag-and-drop, hover leave events or cursor themes.
- Key releases are reported by the client-side decoder only for mapped keys.
- The demo advances phases with a reserved Up-arrow sync key.


- Maximum four windows, one front buffer per window, opaque composition only.
- No window decorations, focus, input routing, dragging or resizing.
- Console output can repaint over composed pixels (no console/window layering).
- Buffer-reuse discipline relies on the client.
- The demo drives clients through a test-only `EVENT` message.
- Single CPU only; validated under QEMU/OVMF.
