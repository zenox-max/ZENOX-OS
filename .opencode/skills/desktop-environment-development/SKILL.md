---
name: desktop-environment-development
description: ZenoxOS desktop shell engineering. Covers the compositor, window manager, taskbar, start menu, widgets, notifications, quick settings, lock and login screens, session management, settings and accessibility. Use when building the graphical user experience or its supporting services.
---

# ZenoxOS Desktop Environment Development

The desktop is the face of ZenoxOS: a compositor, a window manager, a shell
and a set of services that must feel coherent, stay responsive and remain
customizable. ZenoxOS explicitly forbids an Electron-based core shell.

Project context: a full desktop belongs to the practical Linux-kernel-based
track unless the independent kernel has grown processes, user mode, a
filesystem and a GPU-capable driver stack. Be explicit about which track and
which kernel features a desktop component actually runs on.

## Current implementation (M7.3.3: bounded multi-window compositor)

- `/COMPOSITOR.ELF` runs in ring 3, owns the display capability and manages a
  fixed registry of up to four windows with deterministic z-order, composing
  opaque surfaces into a full-screen shared-memory composition buffer and
  presenting only damaged regions through `SYS_DISPLAY`.
- Protocol v2: fixed 136-byte versioned messages, generation-tagged window ids,
  double-buffered surfaces with release acknowledgements, MOVE/RAISE/LOWER/
  SHOW/HIDE, and an EVENT channel used by the scripted demo.
- `/WINCLIENT.ELF` is one window per process; `/SURFTEST.ELF` keeps the
  single-client path working.
- Details: `docs/compositor-protocol.md`, `docs/compositor-architecture.md`.
- Still missing: decorations, focus, input routing, console/window layering.

## Current implementation (M7.3.4: input routing)

- The compositor owns the input stream (`SYS_INPUT`) and routes it: pointer
  events to the topmost visible window under the pointer, keyboard events only
  to the focused window, click-to-focus with raise.
- Protocol v3 adds `INPUT`, `FOCUS_GAINED` and `FOCUS_LOST`; window-local
  coordinates are used for interaction, global ones for reference.
- Focus fallback on hide/destroy/crash is deterministic (topmost visible).
- Clients never read `SYS_INPUT` themselves, so they cannot observe each
  other's input.
- Details: `docs/compositor-protocol.md`.

## Engineering responsibilities

- Compositor: surfaces, damage tracking, frame scheduling, input routing.
- Window manager: stacking/tiling, focus, snapping, workspaces, drag and drop.
- Shell UI: taskbar, start menu, quick settings, notification center.
- Session services: login, lock screen, session manager, idle, power.
- Settings application and the global appearance manager integration.
- Widgets, global search and launcher.
- Accessibility: keyboard navigation, screen reader, contrast, scaling.
- Multi-monitor and DPI handling.
- Crash isolation: the shell must not take the compositor down.

## When this skill activates

- Any desktop shell, window manager or compositor work.
- UI components and settings pages.
- Login/lock/session behavior.
- Accessibility or theming requests.
- Performance problems in the graphical session.

## Required technical knowledge

- Compositor architecture, Wayland-like protocols or an in-house IPC design.
- Surface lifecycle, buffer sharing (DMA-BUF or shared memory), scaling.
- Input: keyboard layout, focus, pointer capture, gestures, touch.
- Window management policies and workspace models.
- IPC: sockets, shared memory, event loops, backpressure.
- UI toolkit and rendering: widgets, layout, animation timing, damage.
- Accessibility APIs and color contrast standards (WCAG).
- Session security: authentication, lock screen correctness, privilege split.
- Design systems: tokens, typography, spacing, motion.

## Recommended workflow

1. Decide the target track and kernel feature prerequisites explicitly.
2. Define the protocol between compositor, shell and applications.
3. Build the compositor with a solid damage-tracking core before eye candy.
4. Implement the taskbar and launcher, then settings and notification center.
5. Integrate the customization engine from the start, not as an afterthought.
6. Add accessibility checks and low-resource mode before release.
7. Test crash recovery: kill the shell, keep the compositor alive.

## Implementation standards

- Event-driven design; no polling loops and no busy-waiting.
- Idle CPU near zero and no continuous 60 Hz repaint when nothing changes.
- UI thread never blocks on disk, network or a hung app.
- Every visual setting comes from the design-token system; no hard-coded colors.
- Keyboard-first navigation and visible focus for every control.
- Every shell process runs with the least privilege it needs.
- IPC messages are validated; apps are untrusted.
- Graceful degradation: animations off, smaller buffers, fewer effects.
- Persist user configuration atomically with validation and rollback.

## Testing and verification

- Automated QEMU sessions with screenshot comparisons for key screens.
- Input automation: open menu, launch app, move/resize/snap windows, switch
  workspaces, lock/unlock.
- Memory and CPU soak tests over hours; idle usage must stay flat.
- Theme switch live and without restart; verify propagation everywhere.
- Kill-and-recover tests for each shell service.
- Accessibility audits: contrast ratios, focus order, scaling 100-200%.
- 2 GB RAM test: the desktop must remain usable, with low-resource mode if needed.

## Common engineering mistakes

- Building a mockup that only looks like an OS instead of a working shell.
- Hard-coded statistics or fake app windows.
- Blocking the compositor on a slow client.
- One giant process where a crash loses the whole session.
- Ignoring focus and keyboard navigation.
- Repainting everything on every change.
- Bundling a browser engine for the core shell (explicitly forbidden).
- Theme colors duplicated across components instead of using tokens.
- No lock-screen security review.

## Security and performance considerations

- Split privileges: compositor (input/display), shell UI, settings daemon,
  notification daemon, each sandboxed as appropriate.
- Lock screen must not be bypassable by focus tricks or synthetic input.
- Clipboard and drag-and-drop are data leaks between apps; mediate them.
- Sandbox widgets and third-party extensions.
- Budget CPU, RAM and GPU per component; measure frame time.
- Support disabling animations and effects for accessibility and low-end PCs.

## Integration with other ZenoxOS components

- `graphics-display-engineering` - rendering backend and display protocol.
- `universal-customization-engine` - the single appearance source of truth.
- `os-security-engineering` - session, lock screen, sandboxing.
- `low-resource-optimization` - idle and memory budgets.
- `app-compatibility-engineering` - launching and integrating foreign apps.
- `system-integration-testing` - E2E desktop tests.

## Documentation requirements

- Desktop architecture diagram and IPC protocol reference.
- Design system and component guidelines.
- Keyboard shortcut reference.
- Accessibility statement and known limitations.
- Track/feature prerequisites for each component.
