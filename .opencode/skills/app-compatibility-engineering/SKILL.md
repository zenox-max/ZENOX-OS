---
name: app-compatibility-engineering
description: ZenoxOS application compatibility engineering for Linux, Windows (Wine/Proton), Android (Waydroid or similar) and web/PWA apps. Covers runtimes, kernel prerequisites, sandboxing and an evidence-based compatibility matrix. Use when evaluating or implementing compatibility layers, packaging apps, or documenting what actually runs.
---

# ZenoxOS App Compatibility Engineering

ZenoxOS aims to run software from four ecosystems. Compatibility is an
engineering claim that requires evidence: a specific app version, a specific
runtime, a test procedure and a recorded result.

Hard rule from the project directive: do not claim compatibility merely because
a compatibility directory, script or runtime exists.

## Engineering responsibilities

- Evaluate and document each compatibility runtime: prerequisites, gaps,
  licensing, security posture, performance overhead.
- Maintain a machine-readable compatibility matrix generated from test runs.
- Define kernel and system prerequisites per runtime (namespaces, seccomp,
  FUSE, binder, user namespaces, 32-bit support, GPU APIs, audio).
- Package runtimes reproducibly: pinned versions, verified downloads.
- Sandbox compatibility layers; they are large attack surfaces.
- Integrate apps into the desktop: launchers, file associations, icons, MIME.
- Measure performance and resource cost per runtime.

## When this skill activates

- Evaluating whether an app or ecosystem can run.
- Adding or updating Wine/Proton, Waydroid, Flatpak/AppImage, PWA support.
- Kernel feature requests originating from a runtime (binder, ashmem,
  user namespaces, FUSE, squashfs, loop devices).
- Writing compatibility documentation or marketing claims.

## Required technical knowledge

- Linux userspace ABI: ELF, dynamic linker, glibc vs musl, syscalls, D-Bus,
  X11/Wayland, PulseAudio/PipeWire, udev.
- Wine architecture: PE loader, `ntdll`, `win32u`, `wow64`, registry, Win32 API
  coverage; Proton adds DXVK/VKD3D/FSR and game-specific patches.
- Android runtime: Waydroid uses LXC + binder + an Android system image;
  alternatives include virtual machines and native translation layers.
- Web apps: Chromium/Gecko engines, PWA manifests, service workers.
- Virtualization: KVM/VMX, WHPX/Hyper-V on Windows hosts, GPU passthrough.
- Sandboxing: seccomp, namespaces, AppArmor/SELinux-like policy, Flatpak portals.
- Licensing: GPL/LGPL components, proprietary app stores, DRM, anti-cheat limits.

## Recommended workflow

1. Define the target app list with exact versions and what "working" means.
2. Build a minimal runtime environment and launch one app end to end.
3. Record kernel features needed; file them against the right skill.
4. Automate the launch and smoke test; capture logs, exit codes, screenshots.
5. Only then mark the matrix entry: works, partial, broken, untested.
6. Re-run the matrix after every runtime or kernel update.

## Implementation standards

- The compatibility matrix is data, not prose, and is regenerated from tests.
- Every entry includes runtime version, kernel version, date and evidence path.
- Never bundle proprietary binaries without a license review.
- Do not run compatibility layers as root; isolate them per app.
- Pin and verify downloads by hash or signature.
- Document known limitations (DRM, anti-cheat, GPU features) honestly.
- Prefer the practical Linux-based track for shipping these runtimes; the
  independent kernel must first provide the prerequisites it wants to claim.

## Testing and verification

- Smoke tests per app: launches, window appears, input works, file save works,
  audio works, exit cleanly.
- Regression suite per runtime update.
- Performance comparison against native execution where meaningful.
- Sandbox boundary tests: app cannot read unrelated user files by default.
- Resource usage: runtime memory and CPU at idle and under load.
- Hardware matrix: software rendering first, then GPU.

## Common engineering mistakes

- Declaring "Windows apps supported" without a single verified app.
- Shipping a massive third-party image and calling it integration.
- Ignoring the 2 GB target while stacking runtimes.
- Missing 32-bit support where the runtime needs it.
- Kernel feature gaps discovered after promising compatibility.
- License violations when redistributing runtimes or stores.
- Fake screenshots or simulated app windows in documentation.
- Treating a web wrapper as native integration.

## Security and performance considerations

- Compatibility runtimes are huge attack surfaces: sandbox them, keep them
  updated, and never grant ambient filesystem or network access.
- Verify runtime downloads; use reproducible setup scripts.
- Measure overhead and memory per runtime; lazy-start them on demand.
- Share immutable runtime images between apps where safe.

## Integration with other ZenoxOS components

- `os-architecture` - keep the two tracks distinct.
- `kernel-development` and `filesystem-engineering` - required kernel features.
- `desktop-environment-development` - app integration and portals.
- `os-security-engineering` - sandboxing and update trust.
- `low-resource-optimization` - runtime cost.
- `system-integration-testing` - automated compatibility matrix.

## Documentation requirements

- Verified compatibility matrix with evidence.
- Runtime architecture and prerequisites.
- Test methodology and how to reproduce an entry.
- Known limitations and legal notes.
