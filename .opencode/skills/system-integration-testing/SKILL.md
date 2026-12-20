---
name: system-integration-testing
description: End-to-end and integration testing for ZenoxOS across boot, kernel, drivers, desktop, customization and power management. Covers the test pyramid, QEMU harnesses, serial assertions, screenshot goldens, input injection, CI gating and regression thresholds. Use before declaring any milestone complete or after cross-cutting changes.
---

# ZenoxOS System Integration Testing

Nothing in ZenoxOS is "done" because it compiles. It is done when an
automated test exercises the real system behavior and the evidence is stored.

## Engineering responsibilities

- Maintain the test pyramid: unit tests, subsystem integration tests, and
  full-system end-to-end tests.
- Own the acceptance criteria of each milestone and their automated checks.
- Run the environment matrix: RAM sizes, display modes, firmware settings,
  device sets, Secure Boot on/off.
- Capture artifacts: serial logs, screenshots, exit codes, kernel counters.
- Gate merges and releases on test results.
- Quarantine flaky tests with an owner and a diagnosis, never silently retry.
- Measure performance regressions with thresholds, not anecdotes.

## When this skill activates

- Completing a milestone or a cross-cutting change.
- Adding a subsystem that interacts with others (desktop + theme + graphics).
- Release validation.
- A bug that unit tests did not catch: add the missing integration test.
- CI failures and flakiness.

## Required technical knowledge

- Test design: arrange/act/assert, determinism, isolation, fixtures, golden
  files with tolerance, property-based testing.
- Headless QEMU automation: serial drivers, monitor sockets, screenshots,
  input injection, timeouts, process cleanup.
- Kernel observability: counters, logs, panic output, PMM/heap statistics.
- CI systems: artifact retention, parallelization, caching, matrix builds.
- Performance measurement: warm-up, variance, percentiles, regression limits.
- Failure injection: missing firmware features, corrupted files, device
  removal, low memory.

## Current ZenoxOS implementation (M4 Stage 6)

- Prove concurrency by inspecting both PCBs at the same instant (interrupts
  disabled) and showing both processes' private counters advance - never by
  sequential exit records alone.
- Count ring-3 timer interrupts (`thread_user_irqs`) as preemption evidence.
- Stress and soak with PMM baselines before, during and after; require an
  exact return to baseline (baselines differ per firmware/CPU configuration).
- Fuzz syscall numbers, pointers, lengths, descriptors and return contexts,
  asserting the documented error codes and unchanged allocator state.
- Audit findings and unresolved risks live in `docs/stage6-verification.md`.

## Recommended workflow

1. Write the acceptance criterion as a failing assertion first.
2. Choose the lowest level that can prove it (unit if possible).
3. For cross-component behavior, script a QEMU E2E session.
4. Assert on observable behavior, not internal implementation details.
5. Store artifacts with the test result.
6. Fix, re-run the whole suite, then run the matrix.
7. Update the status report with the evidence.

## Implementation standards

- Every test cleans up QEMU and temporary files even on failure.
- Every wait has a timeout with a useful diagnostic.
- Tests never modify the host system beyond their temporary directory.
- A test that cannot run (missing tool) fails or skips loudly, never silently.
- Flaky tests are quarantined with a tracked reason.
- The default suite is deterministic and offline.
- Screenshot comparisons allow explicit tolerance or region masks.
- Tests are versioned with the code they test.

## Testing and verification

- Boot to prompt, run every shell command, inject keyboard input, take a
  screenshot, power off.
- Theme apply/rollback and desktop interaction once the desktop exists.
- Storage write/read/power-cut recovery.
- Network only in dedicated tests.
- 2 GB and 512 MB memory runs.
- Soak test: one hour idle and one hour of activity with flat memory.
- Negative tests: invalid input, corrupted config, missing device.
- Performance budget checks: boot time, idle CPU, kernel heap.

## Common engineering mistakes

- Tests that always pass (no real assertion).
- No timeout, hanging CI.
- Leaked QEMU processes between runs.
- Asserting on exact colors or fonts that change with theming.
- Hidden dependence on developer machine state.
- Testing mocks instead of the real system for "integration" tests.
- Claiming a pass without artifacts.
- Running destructive operations on the host.
- Retrying until green.

## Security and performance considerations

- Feed the system untrusted input: corrupted images, malformed packets,
  hostile themes.
- Verify privilege boundaries and sandbox behavior, not just happy paths.
- Keep the suite fast enough to run on every change; split slow tests.
- Track resource usage of the test harness itself.

## Integration with other ZenoxOS components

- `qemu-kernel-testing` - reusable boot harness.
- `os-build-toolchain` - CI entry point and artifacts.
- Every subsystem skill: each provides its acceptance tests and fixtures.
- `low-resource-optimization` - performance thresholds.
- `os-documentation` - status and evidence reporting.

## Documentation requirements

- Test plan and matrix.
- How to run each suite and reproduce failures.
- Current pass/fail status per milestone.
- Known flaky tests with owners and causes.
