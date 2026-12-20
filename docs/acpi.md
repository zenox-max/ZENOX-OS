# ZenoxOS ACPI Infrastructure

Status: M3. Implemented in `src/acpi.c` / `src/acpi.h`, consumed by the APIC
layer, the SMP groundwork, the timer and the power manager.

## Purpose

ACPI is the platform description of an x86-64 PC: where the interrupt
controllers are, how many processors exist, where the HPET lives and how to
power the machine off. ZenoxOS parses only what it needs, validates everything,
and never trusts a table blindly.

## Discovery and validation

1. The RSDP pointer comes from the UEFI configuration table and is stored in
   `boot_info_t.acpi_rsdp` during the boot phase.
2. `acpi_init(rsdp)` validates the RSDP signature (`"RSD PTR "`) and its
   20-byte v1 checksum. For revision 2 and later it also validates the
   extended checksum over the full RSDP length.
3. The XSDT is preferred (revision >= 2, 8-byte entries); the RSDT is the
   fallback (4-byte entries).
4. Every table is validated before use:
   - signature match,
   - length >= the 36-byte SDT header and <= 16 MiB (sanity bound),
   - byte checksum == 0.
   Invalid tables are counted (`tables_invalid`) and skipped.
5. Only the first FADT, MADT and HPET are used.

`acpi_checksum_ok()` is public so the self-test can prove both that a valid sum
passes and that a corrupted buffer fails.

## FADT (`FACP`)

Fields are read by their ACPI-defined offsets, after checking the table length:

| Field | Offset | Use |
|---|---|---|
| `SCI_INT` | 46 | Interrupt the SCI is wired to (reported) |
| `PM1a_CNT_BLK` | 64 | ACPI S5 power off |
| `PM_TMR_BLK` | 76 | ACPI power-management timer port (reported) |
| `RESET_REG` | 116 (12-byte GAS) | Preferred reboot path when it is an I/O port |
| `RESET_VALUE` | 128 | Value written to reset |
| `X_PM1a_CNT_BLK` | 172 (12-byte GAS) | Preferred power-off port when present |

The PM1a control port is resolved once at boot and stored in `acpi_info_t`, so
power management keeps working after paging removes access to firmware tables.

## MADT (`APIC`)

Entries are walked with strict bounds: `offset + 2 <= length` and
`offset + entry_length <= length`, with `entry_length >= 2`.

| Type | Meaning | Stored |
|---|---|---|
| 0 | Processor Local APIC | APIC id, enabled flag |
| 1 | I/O APIC | id, MMIO address, GSI base |
| 2 | Interrupt Source Override | bus, source IRQ, GSI, flags |
| 5 | LAPIC address override | 64-bit LAPIC base |
| 9 | x2APIC | 32-bit APIC id, enabled flag |

Limits: 64 CPUs, 8 I/O APICs, 32 overrides (fixed arrays in `acpi_info_t`).
Defaults: LAPIC base `0xFEE00000` when not described.

## HPET

From the HPET table: the address-space id and base address of the event timer
block, plus the minimum tick. When the base is a memory address, the general
capabilities register is read during discovery (firmware memory is still
identity-mapped) to extract the period in femtoseconds, the comparator count
and whether the counter is 64-bit. The HPET is **discovered and validated but
not yet used for timekeeping** - the APIC timer is calibrated against the PIT.
Using it as a high-resolution reference is a future improvement.

## Failure behavior

- No RSDP or an invalid RSDP: ACPI is unavailable; the kernel continues with
  the legacy PIC and fixed power-off ports.
- Missing MADT: no APIC; legacy PIC path.
- Missing FADT: power off uses fixed fallback ports.
- Malformed individual tables: counted, skipped, no crash.

## Testing and evidence

- Kernel self-test `ACPI discovery + validation`: RSDP valid, MADT and FADT
  present, at least one CPU, checksum helper positive and negative cases.
- The `acpi` shell command prints everything discovered; the boot integration
  test asserts its output.
- Verified in QEMU 11.2 + OVMF (q35): `RSDP r2, 6 tables (0 invalid), 1 CPU,
  1 IOAPIC, HPET yes`.

## Known limitations

- No DSDT/SSDT AML interpreter: no namespace, no hotplug, no battery or
  embedded controller handling.
- No MCFG (PCIe ECAM), SRAT/SLIT (NUMA) or BERT/EINJ support.
- x2APIC entries are stored, but x2APIC mode is not enabled.
- ACPI tables are not re-read after boot.

## Security notes

Firmware tables are treated as untrusted input: length bounds, checksums and
signature checks precede every field access. No AML is executed, which removes
the largest ACPI attack surface. Pointers found in tables are only dereferenced
during the pre-paging phase, where firmware memory is identity-mapped, and the
extracted values are copied into kernel-owned structures.
