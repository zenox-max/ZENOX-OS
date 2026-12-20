# ZenoxOS Boot Sequence

Status: describes kernel 0.1.0 as implemented and verified in QEMU 11.2 + OVMF.

## Overview

```
UEFI firmware (OVMF)
  -> loads \EFI\BOOT\BOOTX64.EFI from the FAT ESP or the El Torito image of the ISO
  -> efi_entry()                 src/boot.c
       Boot Services: GOP, memory map, RSDP, loaded-image info
       ExitBootServices()
  -> zenox_entry(&boot_info)     src/arch/entry.asm  (switches to the guarded kernel stack)
       kernel_main()             src/kernel.c     (never returns to firmware)
       serial, framebuffer console, memory, CPU tables, interrupts, timer, shell
```

## 1. Firmware phase

OVMF performs SEC/PEI/DXE/BDS initialization, enumerates the boot options and
loads the ZenoxOS EFI application. With a FAT ESP directory it appears as a
hard disk (`Boot0002`); with the ISO it appears as a DVD-ROM and the El Torito
UEFI boot image is used. Both paths were verified.

## 2. UEFI boot phase (`src/boot.c`)

`efi_entry(ImageHandle, SystemTable)` calls `run_boot_phase`:

1. Zero `g_boot` (static `boot_info_t`); copy the firmware vendor string and
   revision.
2. Locate the ACPI RSDP: ACPI 2.0 configuration-table GUID first, then a
   signature scan (`"RSD PTR "`) as a fallback.
3. Query the Loaded Image Protocol for the image base and size.
4. Disable the firmware watchdog (`SetWatchdogTimer(0, 0, 0, NULL)`).
5. `setup_gop`:
   - `LocateProtocol(Graphics Output Protocol)`;
   - `QueryMode` over every mode; accept 32-bpp RGB/BGR/bitmask modes from
     640x480 to 1920x1200, preferring 1280x720, then 1280x800, 1024x768, and so on;
   - `SetMode(best)`; read `Mode->Info`, `FrameBufferBase`, `FrameBufferSize`;
   - fill `zx_framebuffer_t` (base, size, width, height, stride, pixel format,
     channel masks);
   - free every `Info` buffer with `FreePool`.
6. `GetMemoryMap` into the static 128 KiB `g_mmap_buf`, then
   `ExitBootServices(ImageHandle, MapKey)` with up to 8 retries (the map key
   changes whenever the firmware allocates).
7. Fill `zx_memmap_t` (map pointer, size, descriptor size/version, key) and call
   `zenox_entry(&g_boot)`.

### Handoff contract (`src/bootinfo.h`)

- `fb` - framebuffer description; `valid` only if GOP setup succeeded.
- `memmap` - descriptor array in static storage plus its key.
- `acpi_rsdp` - may be NULL.
- `firmware_revision`, `firmware_vendor[64]`.
- `image_base`, `image_size`.

Only static buffers and firmware-described memory appear here. No Boot Services
pointer is ever stored in `boot_info_t`.

## 3. Kernel phase (`src/kernel.c`)

`zenox_entry` runs with interrupts disabled (`cli`) and in this order:

| Step | Call | Why this order |
|---|---|---|
| 1 | copy `boot_info` to `g_boot` | static data survives |
| 2 | `serial_early_init()` | first debug channel |
| 3 | `gfx_init(&fb)` | halt on failure - no fallback console |
| 4 | `console_init()` | needed before any `kprintf` |
| 5 | `pmm_init(&memmap)` | needed before any allocation |
| 6 | boot banner | identity, image address, firmware |
| 7 | `cpu_init()` | GDT/IDT (256 gates)/PIC remap before interrupts |
| 8 | `acpi_init(rsdp)` | validate ACPI tables while firmware memory is reachable |
| 9 | `paging_init(&g_boot)` | build the address space, W^X, guard page, load CR3 |
| 10 | `apic_init(acpi)` | LAPIC/IOAPIC bring-up; masks the 8259 on success |
| 11 | `smp_init(acpi)` | enumerate processors, prepare per-CPU data and AP stacks |
| 12 | `irq_init()` | vector registry |
| 13 | `timer_init()` | calibrate, start APIC timer (TSC-deadline if supported) or PIT |
| 14 | `keyboard_init()`, `serial_enable_irq()` | driver setup |
| 15 | `irq_attach_isa(1/4)`, unmask | route keyboard and COM1 |
| 16 | `syscall_init()` | SYSCALL/SYSRET MSRs and the call table |
| 17 | `sti` | interrupts may now arrive |
| 18 | `sched_start()` | preemption enabled |
| 19 | `shell_run()` | never returns |

The boot log is mirrored to COM1 and to the framebuffer.

## 4. Shell

The shell is an event loop: read a keyboard event, then a serial event, draw
the line editor, and `hlt` when idle (the PIT wakes it every 10 ms). The status
bar refreshes once per second. Commands: `help about clear cpu date echo logo
mem poweroff reboot selftest uptime`.

## 5. Failure handling

| Failure | Behavior |
|---|---|
| No usable GOP mode | Message on UEFI `ConOut`, return `EFI_UNSUPPORTED` to firmware |
| `ExitBootServices` fails | Message on `ConOut`, return the error |
| Framebuffer init fails in kernel | Serial message, halt |
| CPU exception | Panic dump (vector, error code, RIP/CS/RFLAGS/RSP/SS/CR2, GPRs), halt |
| Poweroff cannot reach ACPI S5 | Try ACPI PM1a_CNT, then fixed ports, then halt |
| Reboot | 8042 reset line, PCI reset control register, triple fault fallback |

## 6. Firmware and machine configuration

- `-machine q35` is required. On the default `pc` (i440fx) machine the 4 MiB
  OVMF pflash region hangs in early firmware; this was reproduced and is why
  the scripts pin q35.
- Firmware code comes from QEMU (`share/edk2-x86_64-code.fd`). The writable VARS
  store is created blank; OVMF initializes it on first boot. The downloadable
  nightly OVMF CODE image hung even on q35 in testing and is no longer used.
- Boot media: FAT ESP directory (`fat:rw:`) or ISO (`-cdrom`).

## 7. Known platform quirks and their fixes

| Symptom | Root cause | Fix |
|---|---|---|
| Firmware never reaches BDS on `pc` | 4 MiB pflash layout on i440fx | use `q35` |
| Triple fault right after the memory line | `gdt_flush` loaded data segment registers with the code selector `0x08` -> `#GP(8)` before the IDT existed | reload DS/ES/FS/GS/SS with `0x10`, then far-return to the code selector |
| Serial bursts truncated | 16550 IRQ edge lost during handler exit; Windows stdio pipe drops bytes | level-triggered ELCR for IRQ4, IIR-driven drain, polling fallback, TCP serial in tests |
| Enter key ignored in tests | QEMU's Windows stdio backend does not deliver a lone CR | harness sends LF; kernel accepts CR and LF |

## 8. Debugging recipe

1. Read `build\serial.log` first.
2. Capture the screen: QEMU monitor `screendump build/screen.ppm`, then convert to PNG.
3. Inspect CPU state: monitor `info registers`, `info irq`, `info mem`.
4. Trace exceptions: `-d int,cpu_reset -D build/qemu.log`.
5. Map a faulting RIP to a symbol: subtract the image base printed in the boot
   banner, then look up the RVA in `build\zenox.map`.
6. For firmware-vs-kernel questions, screenshot the firmware console: a black
   "Guest has not initialized the display" screen means the firmware itself is
   stuck, not the kernel.
