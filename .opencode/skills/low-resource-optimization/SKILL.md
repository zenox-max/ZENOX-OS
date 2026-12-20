---
name: low-resource-optimization
description: Resource budget engineering for ZenoxOS. Covers the 2 GB minimum hardware target, memory accounting, lazy loading, idle CPU, boot time, storage footprint, animation cost and profiling. Use when a feature risks resource growth, when tuning the system, or when validating the lightweight claim.
---

# ZenoxOS Low-Resource Optimization

ZenoxOS claims to be lightweight. That claim is only meaningful if it is
measured: each subsystem declares a budget and each release verifies it.

The 2 GB figure is the minimum supported hardware, not a memory target. The
system should be comfortable at 2 GB and scale up to 4-8 GB and beyond.

## Engineering responsibilities

- Maintain the resource budget table: RSS idle/peak, CPU idle, boot time,
  storage, GPU/frame cost per component.
- Measure before and after every significant change; reject regressions.
- Enforce lazy loading, caching limits and eviction.
- Track idle behavior: tickless where possible, no polling loops.
- Keep the kernel image and installed system small.
- Provide a low-resource mode that disables optional effects.
- Detect memory pressure and degrade gracefully instead of panicking.

## When this skill activates

- A new service, daemon, runtime or desktop component is added.
- Boot time or memory usage increases.
- The 2 GB target is at risk.
- Profiling, benchmarking or release validation.
- Any claim of "lightweight", "fast" or "low memory" in docs.

## Required technical knowledge

- Memory accounting: RSS, PSS, USS, shared pages, page cache, slab, zram/swap.
- Allocation lifetimes: lazy loading, copy-on-write, mmap, pooling, arenas.
- CPU measurement: cycles, idle time, wakeups, context switches, tick rate.
- Boot time: firmware, kernel init, service startup, desktop ready.
- Storage: binary size, compression, deduplication of assets.
- Profiling methodology: counters first, then sampling, then micro-optimization.
- Amdahl's law and where not to optimize.

## Recommended workflow

1. Establish a baseline: boot time, idle CPU, kernel heap, image size.
2. Set a budget for the new component before writing it.
3. Instrument and measure; record numbers in `docs/`.
4. Optimize the biggest contributor, then re-measure.
5. Test at 2 GB and at a deliberately small size (512 MB) to find cliffs.
6. Run a soak test to catch leaks and slow growth.
7. Publish the numbers in the status report.

## Implementation standards

- No unbounded caches, logs, queues or history buffers.
- Load optional modules on demand; unload or release when idle.
- Avoid busy loops; use interrupts, waits or `hlt`.
- Animations must be droppable and driven by damage, not a fixed 60 Hz.
- Compression and asset packing for the install image.
- Every persistent service must justify its idle cost in its documentation.
- Never ship debug builds as release builds.

## Testing and verification

- QEMU runs at 2 GB and 512 MB; note behavior and any OOM.
- Boot-to-prompt time measured over several runs.
- Idle CPU measured by tick counter and host process CPU usage.
- Heap and PMM counters before/after a workload; leak detection over hours.
- Binary size and file count of the ESP tracked per build.
- Frame time and redraw cost for desktop components.
- Regression thresholds enforced in the integration test.

## Common engineering mistakes

- Measuring only RSS and missing shared/page-cache costs.
- Keeping every app, theme or font preloaded.
- Infinite animations or polling timers.
- Memory leaks hidden by a growing heap.
- Adding a daemon per feature.
- Optimizing code that is not the bottleneck.
- Claiming "lightweight" without any measurement.
- Testing only on a high-memory developer machine.

## Security and performance considerations

- OOM handling must not panic the system when user processes exist; enforce
  quotas and per-app limits.
- Resource exhaustion is a denial-of-service vector: rate-limit and account.
- Swap, if used, should be encrypted.
- Optimization must be driven by measurements: track idle CPU, wakeups, frame
  time and boot time, and guard them with regression thresholds.

## Integration with other ZenoxOS components

- Every subsystem, especially `desktop-environment-development`,
  `universal-customization-engine`, `app-compatibility-engineering`,
  `memory-management` and `process-scheduling`.
- `system-integration-testing` enforces the budget thresholds.

## Documentation requirements

- Resource budget table per component with measured values.
- Measurement methodology and commands.
- Benchmark history and regression reports.
- What low-resource mode disables.
