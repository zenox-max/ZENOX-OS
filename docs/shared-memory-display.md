# ZenoxOS Shared Memory and User Display Output

Status: M7.3.1. Implemented in `src/shm.c/.h`, `src/display.c/.h`,
`src/syscall.c/.h`. This is the kernel mechanism for the future user-space
compositor (`docs/compositor-architecture.md`); no compositor exists yet.

## Shared memory (`SYS_SHM = 23`)

```
long shm(uint64_t op, uint64_t arg, zx_shm_result_t *out);
```

| op | arg | effect |
|---|---|---|
| `ZX_SHM_CREATE` (0) | size in bytes | allocates an object and maps it into the caller |
| `ZX_SHM_MAP` (1) | handle | maps an existing object into the caller (idempotent) |
| `ZX_SHM_UNMAP` (2) | handle | removes the caller's mapping |
| `ZX_SHM_INFO` (3) | handle | reports size and reference count |

Result structure (32 bytes, identical in kernel and user space, asserted on
both sides):

```c
typedef struct {
    uint64_t handle;  /* capability, never zero */
    uint64_t address; /* mapped user address (create/map) */
    uint64_t size;    /* object size, page rounded */
    uint64_t refs;    /* current number of mappings */
} zx_shm_result_t;
```

### Handles and authorization

A handle is `(generation << 32) | slot`. The generation increments whenever an
object is destroyed, so a reused slot can never revive an old handle (and the
generation is never zero - handle 0 is reserved as the "create" argument).
There is no enumeration call: possession of the handle is the capability, and
handles are transferred over private pipes, like file descriptors. The
creator's pid is recorded for diagnostics only; it is not an authorization
rule.

### Mapping rules

- Mappings live at `SHM_VA_BASE` (64 TiB + 1 GiB) plus one 8 MiB stride per
  mapping slot, far above the ELF image, the user stack and the test pages.
- Pages are mapped with `PTE_WRITE | PTE_USER | PTE_NX`: writable user data,
  never executable, never kernel memory.
- Objects are contiguous, page-aligned PMM runs (zeroed on allocation),
  bounded to 8 MiB (`SHM_MAX_PAGES = 2048`).
- Limits: 8 objects and 16 mappings system-wide.

### Lifecycle

| Case | Behavior |
|---|---|
| Create | slot + mapping allocated, pages mapped, refs = 1 |
| Second process | `shm_map` maps the same physical pages, refs + 1 |
| Repeated map | idempotent: same address returned, refs unchanged |
| Map failure | all partially mapped pages are unmapped, nothing allocated |
| Process exit | `shm_release_process` runs **before** the address space is destroyed |
| Explicit unmap | pages unmapped, refs - 1 |
| Final release | pages returned to the PMM, generation incremented |
| Slot reuse | the old handle is invalid (generation mismatch) |
| Allocation failure | `-ENOMEM`, no state change |
| Partial init failure | pages freed, slot and generation restored |

The ordering in process teardown is mandatory: the shared pages are owned by
the object, so the address space must never free them as if they were private.

### Errors

`-EINVAL` (zero/oversized size, invalid op), `-ENOMEM` (PMM or mapping
failure), `-EBADF` (unknown or stale handle, not mapped), `-EMFILE` (object or
mapping table full), `-EFAULT` (bad result pointer).

## Display output (`SYS_DISPLAY = 24`)

```
long display(uint64_t op, uint64_t arg, void *out);
```

| op | out | arg |
|---|---|---|
| `ZX_DISPLAY_INFO` (0) | `zx_display_info_t *` | - |
| `ZX_DISPLAY_ACQUIRE` (1) | `zx_display_info_t *` | - |
| `ZX_DISPLAY_RELEASE` (2) | - | - |
| `ZX_DISPLAY_PRESENT` (3) | - | `zx_display_blit_t *` |

```c
typedef struct { uint32_t width, height, pitch, bpp, format;
                 uint32_t red_mask, green_mask, blue_mask, owned; } zx_display_info_t; /* 36 B */
typedef struct { uint64_t address; int32_t x, y, w, h;
                 uint32_t pitch, format; } zx_display_blit_t;                              /* 32 B */
```

### Authorization

Exactly one process owns the display at a time: `ACQUIRE` succeeds unless a
*live* process owns it (`-EBUSY`). Ownership is by pid; ZenoxOS pids are
monotonic and never reused, so a stale owner cannot be mistaken for a new
process, and liveness is checked against the process table. `PRESENT` by a
non-owner returns `-EPERM`. This is the minimal capability mechanism; no
service manager exists yet.

### Presentation contract

`PRESENT` copies the rectangle `(x, y, w, h)` from a user buffer into the live
framebuffer:

- the rectangle must be entirely inside the display (`-EINVAL`, no clipping);
- `format` must equal the display format (`-EINVAL`);
- `pitch >= w * 4` and `w * 4 <= 8192` (`-EINVAL`);
- every source row is copied through `copy_from_user` into a bounded kernel
  bounce row, so an invalid user range yields `-EINVAL` and kernel memory is
  never exposed;
- rows are written with the live framebuffer's own pitch;
- the pointer overlay is refreshed afterwards (`gfx_live_modified`).

Measured under QEMU/TCG: a 16 KiB partial present takes 224 us (~71 MiB/s to
MMIO); the earlier renderer benchmark measured MMIO fills at ~37 ns/pixel.

### Coexistence with the console

The text console keeps drawing to the same framebuffer. While a graphical
owner runs as a foreground process the shell is blocked, but the console can
still repaint over presented pixels on its next update. Resolving this layering
is compositor work (M7.3.2+), documented in
`docs/compositor-architecture.md`.

## Static memory

Object table (`8 x 32 B`), mapping table (`16 x 40 B`), display ownership
(8 B), and an 8 KiB bounce row for presentations. No heap allocation at
runtime beyond shared objects themselves.

## Security notes

- All user pointers are validated against the live page tables; the documented
  TOCTOU window between validation and copy remains.
- Single CPU only: state changes run with interrupts disabled; no SMP safety is
  claimed.
- A handle holder can map the object; there is no per-process permission list
  yet (capability-by-possession, like descriptors).
- The display is validated and bounded but the owner can paint arbitrary
  content - that is its purpose; ownership is exclusive.

## Tests

- Kernel suite `shared memory + display`: create/invalid sizes/bad handle,
  cross-process mapping (data observed after an address-space switch), exit
  cleanup, reference counts, pool bound, stale-handle rejection, PMM
  restoration, display info/acquire/present verified on screen and restored,
  invalid present requests, non-owner rejection, release, and the measured
  partial-present throughput.
- Ring 3 `/SHMTEST.ELF`: parent creates and writes, child maps the same handle
  and writes back, parent verifies; display info/acquire/present/release and
  invalid requests.

## Known limitations

- No explicit permissions per object, no named objects, no file-backed mappings.
- No `mmap`/demand paging: objects are fixed-size and fully committed.
- No non-blocking or `poll`-style display/input integration yet.
- The display owner paints over the console; layering is future compositor work.
- Validated under QEMU/OVMF only; single CPU only.
