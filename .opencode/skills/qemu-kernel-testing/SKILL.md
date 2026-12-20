---
name: qemu-kernel-testing
description: Booting and testing ZenoxOS under QEMU with OVMF. Covers headless runs, pflash firmware, serial capture, monitor automation, keyboard injection, screenshots, GDB debugging, timeouts and clean process teardown. Use when verifying any boot, kernel, driver or UI change or reproducing firmware bugs.
---

# ZenoxOS QEMU Kernel Testing

QEMU + OVMF is the primary test environment for the kernel research track.
Every change must be verifiable in it before hardware is involved.

## Engineering responsibilities

- Maintain the headless test harness (`tools/test_boot.py`) and the interactive
  launcher (`run.ps1`).
- Provide deterministic, self-cleaning test runs with captured artifacts.
- Automate input: serial keystrokes and the QEMU monitor `sendkey` for PS/2.
- Capture screenshots and assert on serial output.
- Expose debugging configurations: GDB stub, interrupt logs, reset logs.
- Run the same image under different RAM sizes, display modes and devices.
- Detect and diagnose hangs as firmware hangs vs kernel hangs.

## When this skill activates

- Any kernel, boot, driver or UI change that must be verified.
- Reproducing a boot failure or a panic.
- Adding a device to the test matrix.
- CI or release validation.

## Required technical knowledge

- QEMU options: `-drive if=pflash`, `fat:rw:`, `-vga std`, `-display none`,
  `-serial stdio|file`, `-monitor tcp`, `-no-reboot`, `-d int,cpu_reset`,
  `-s -S`, `-accel whpx|tcg`, `-object filter-dump`.
- OVMF: CODE is read-only pflash, VARS is writable pflash; a clean VARS per test
  avoids NVRAM-dependent flakiness.
- QEMU monitor commands: `sendkey`, `screendump`, `info registers`, `info mem`,
  `info mtree`, `info irq`, `info status`, `xp`.
- Serial console pitfalls: buffering, CR/LF translation, reading concurrently
  from the process pipe without deadlocking. On Windows, QEMU's stdio backend
  drops bytes from bursts and a lone CR, so the ZenoxOS harness uses a TCP
  serial chardev and sends LF.
- Process management: always terminate QEMU on failure; unique monitor ports.
- PE/COFF inspection with `llvm-readobj` when the firmware refuses the image.

## Recommended workflow

1. Build first: `.\build.ps1`.
2. Run headless: `python tools\test_boot.py`.
3. If boot hangs, capture a screenshot of the firmware console to see whether
   the EFI application was loaded at all.
4. Add serial breadcrumbs in the boot phase when the failure point is unclear.
5. Use `-d int` plus the log file to inspect exceptions and resets.
6. Use `-s -S` and GDB (`target remote :1234`) for kernel-level breakpoints.
7. After the fix, re-run the full harness and the RAM-size matrix.

## Implementation standards

- Tests must assert on content, not just "QEMU started".
- Always use `try/finally` to kill QEMU and close monitor sockets.
- Time out every wait; never hang CI forever.
- Fresh VARS copy per run unless the test is specifically about NVRAM.
- Use forward slashes in QEMU paths on Windows.
- Capture and store serial logs and screenshots as artifacts.
- Separate deterministic default tests from network/device-dependent ones.
- Fail with the last N lines of serial output, not a bare timeout.

## Testing and verification

- Boot to shell, run a command, inject a key, take a screenshot, power off.
- 256 MiB, 2 GiB and 5 GiB RAM runs (the last exercises memory above 4 GiB).
- `tools/test_boot.py` options: `--iso`, `--memory MiB`, `--smp N`, `--cpu MODEL`,
  `--machine NAME`, `--qemu-arg=...` for environment-specific runs.
- Multiple display modes and pixel formats.
- Network on/off; devices added one at a time.
- Deliberate panic test: exception output is correct.
- Parallel test runs on distinct monitor ports.

## Common engineering mistakes

- Writing to the OVMF CODE pflash instead of the VARS copy.
- Reusing a dirty VARS file and chasing phantom behavior.
- Omitting `-no-reboot`, causing an endless reboot loop.
- Blocking on a serial pipe that never delivers the expected prompt.
- Assuming the prompt string is exact while the kernel is still booting.
- Forgetting to kill QEMU, leaving background processes.
- Stale build artifacts tested instead of the current build.
- Reading the monitor without handling its echo/ANSI sequences.
- Path with spaces not quoted.

## Security and performance considerations

- QEMU isolates the guest; still avoid passing host devices or host directories
  unless needed by the test.
- Verify OVMF blobs from a trusted source.
- Use WHPX acceleration when available on Windows; keep TCG as a compatibility
  path and record which was used.
- Keep test runtime bounded; parallelize independent cases.

## Integration with other ZenoxOS components

- `os-build-toolchain` - produces the image under test.
- `uefi-boot-development` - OVMF and boot media layout.
- `kernel-development` - serial diagnostics.
- `system-integration-testing` - the harness is a building block.
- `interrupt-management` - `info irq` and exception logs.

## Documentation requirements

- How to run interactive and headless tests.
- Monitor ports, artifact locations and log formats.
- Debug recipes for common failures (no boot, triple fault, black screen).
- Known flaky tests and their causes.
