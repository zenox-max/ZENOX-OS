# ZenoxOS Compositor Protocol v1 (single surface)

Status: implemented in M7.3.2 by `user/compositor.c` (`/COMPOSITOR.ELF`) and
`user/surftest.c` (`/SURFTEST.ELF`); definitions in `user/comp.h`.
`docs/compositor-architecture.md` describes the long-term architecture; this
document describes what exists.

## Roles and ownership

- **Client (application)**: owns the shared-memory surface (pixel buffers),
  draws into it, commits damage, waits for buffer release acks.
- **Compositor**: owns the display capability (`SYS_DISPLAY`), validates and
  merges damage, forwards bounded presentation requests, acknowledges
  buffers.
- The kernel owns memory protection, the shared mappings, input events and
  the actual framebuffer copy.

There is no service manager yet. The client creates two pipes and spawns the
compositor with `spawn_stdio`:

```
client --(pipe A: write)--> COMPOSITOR.ELF stdin  (fd 0)
client <--(pipe B: read)--- COMPOSITOR.ELF stdout (fd 1)
```

The compositor's diagnostics go to fd 2 (the console); its stdout is the
protocol channel and is never used for text.

## Message ABI

`comp_msg_t` is a fixed 136-byte structure (static-asserted in `comp.h`):
`type, version, size, surface, buffer, shm_handle, x, y, w, h, pitch, format,
damage_count, damage[4][4], error`. Every receiver validates `type`, `version`,
`size` and all fields.

| Message | Direction | Meaning |
|---|---|---|
| `HELLO` | client -> comp | protocol version |
| `WELCOME` | comp -> client | display width/height in `x/y`, pitch in `w`, format |
| `CREATE` | client -> comp | `shm_handle`, surface `w/h/pitch/format` |
| `CREATED` | comp -> client | `surface`, window position `x/y`, size `w/h` |
| `COMMIT` | client -> comp | `buffer`, `damage_count`, `damage[][]` |
| `RELEASE` | comp -> client | `buffer` may be reused |
| `DESTROY` / `DESTROYED` | client/comp | surface teardown |
| `ERROR` | comp -> client | `error` code |
| `SHUTDOWN` | client -> comp | orderly compositor exit |

Error codes: `VERSION`, `STATE`, `INVALID`, `NOMEM`, `BUSY`, `DISPLAY`.

## Surface and buffer synchronization

- The client creates one shared-memory object holding **two** buffers of
  `pitch * height` bytes (`SYS_SHM_CREATE`), and passes the capability handle
  in `CREATE`; the compositor maps it (`SYS_SHM_MAP`).
- Buffer states: *free* (the client may write) or *held* (committed, the
  compositor may read). The client must not write a held buffer, and must wait
  for `RELEASE` before reusing it.
- The compositor rejects a commit of an already-held buffer, an out-of-range
  buffer index, or damage outside the surface.
- Shared memory provides no synchronization by itself: this protocol is the
  synchronization. A malicious client can still write a held buffer (the
  mapping is writable by both); the compositor cannot prevent that and trusts
  the client to honor the protocol. Documented limitation.

## Damage semantics

- 1..4 rectangles per commit, each `x >= 0, y >= 0, w > 0, h > 0,
  x+w <= surface width, y+h <= surface height`, otherwise `ERROR INVALID`.
- Touching/overlapping rectangles are merged into bounding boxes; if the
  merged list exceeds four entries it degrades to one full-surface rectangle.
- Each final rectangle becomes one `SYS_DISPLAY_PRESENT` call (source offset
  inside the buffer, surface pitch, window-translated destination). The
  first surface frame is a full-surface commit; later frames are partial.

## Compositor window placement

`win_x = display.width - surface.w - 24`, `win_y = display.height - surface.h -
64` (clamped to 0). Returned to the client in `CREATED`.

## Lifecycle

| Event | Result |
|---|---|
| Client crash / pipe close | compositor reads EOF, unmaps the surface, releases the display, exits |
| Compositor failure | the client's pipe reads fail; the client exits; the shared object is released by process teardown |
| Display busy (previous owner exiting) | the compositor retries `ACQUIRE` for up to ~1 s |
| Normal shutdown | `DESTROY` -> `DESTROYED` -> `SHUTDOWN` -> compositor exits after releasing the display |

Recovery is by re-running the client (a new compositor instance); verified by
running the client again after a crash and after a normal exit.

## Display and console coexistence

The compositor presents directly to the live framebuffer through
`SYS_DISPLAY`; the text console continues to draw its own content. Presented
pixels can be overwritten by console repaints - a documented limitation until a
real windowing layer exists. The kernel pointer overlay is refreshed after
every present (`gfx_live_modified`), so it never leaves stale pixels.

## Current limitations

- Exactly one application surface and one client per compositor instance.
- No window manager, z-order, decorations, focus or multi-client rendezvous
  (no named channels / service manager).
- Opaque pass-through composition only (no per-pixel blending by the
  compositor).
- No vsync or frame pacing; each commit is presented immediately.
- Console/pointer layering is not solved (compositor paints over the console).
- Buffer-reuse discipline relies on the client following the protocol.
