# ZenoxOS Partition Management

Status: M5 Stage 2. Implemented in `src/partition.c/.h` over the block layer.

## Model

`partition_scan(block_device_t *parent, partition_table_t *table)` parses the
partition table of a disk and fills one bounded child block device per accepted
partition. Parsing is filesystem-independent and never writes to the disk.

```
block device (whole disk)
   -> partition_scan()  GPT (protective MBR) or MBR
        -> partition_t { start, count, type/unique GUID, attributes, ... }
             -> block_device_t dev   bounded view [start, start+count)
                  -> VFS / FAT mount layer
```

`partition_t` carries the scheme, type and unique GUIDs, start LBA, sector
count, attributes, boot flag, MBR type and the bounded device. Up to 8
partitions are exposed.

## Bounded views

`partition_view_init(part, parent, start, count)` creates a child
`block_device_t` whose `read`/`write` translate `lba` to `parent.start + lba`
and reject any request where `lba > count` or `count > count - lba`. Overflow
is impossible by construction, and a partition can never reach a neighbouring
partition's sectors. The view inherits the parent's sector size and read-only
flag.

## GPT

The protective MBR is checked first (signature `0x55AA` and a type `0xEE`
entry); a disk with a protective MBR is never interpreted as an MBR partition
table.

Each GPT header is validated before use:

- signature `EFI PART`, revision `0x00010000`;
- header size >= 92 and <= the device sector size;
- header CRC32 (computed over the header with the CRC field zeroed);
- `my_lba` matches the location read, `alternate_lba` is valid and different;
- `first_usable <= last_usable < capacity`;
- `entries_lba` and the entry array fit inside the device;
- `1 <= num_entries <= 128`, `128 <= entry_size <= 512`, entry size multiple of 8;
- entries array CRC32 matches the header.

Entry fields extracted: type GUID, unique GUID, first LBA, last LBA, attributes.
Unused entries (zero type GUID) are skipped. Entries must satisfy
`first_usable <= first <= last <= last_usable < capacity`.

Overlaps between accepted partitions are rejected.

### Primary and backup

Both headers are read. Behavior:

| Situation | Result |
|---|---|
| Primary valid | Primary is used |
| Primary invalid, backup valid | Backup is used (`gpt_primary_ok = false`) |
| Both invalid | The primary error is returned |
| Both valid but entries/geometry disagree | Primary is used, `gpt_inconsistent = true` |

## MBR

- Signature `0x55AA` required.
- The four primary entries are parsed: status, type, start LBA, sector count.
- Empty entries (type 0, LBA 0, count 0) are skipped.
- Entries must have `lba != 0`, `sectors != 0`, no `lba + sectors` overflow and
  `lba + sectors <= capacity`.
- Overlapping entries are rejected.
- Type `0xEE` is recognized as protective and excluded.
- Extended containers (`0x05`, `0x0F`, `0x85`) are reported as
  `extended = true` but their EBR chain is **not** parsed (documented
  limitation) - they are never silently treated as a single partition.
- A malformed entry rejects the whole table with an error rather than being
  silently dropped.

## Fixtures

`tools/make_fs_images.py` builds deterministic images:

- `test-gpt.img`: GPT with FAT12, FAT16 and FAT32 partitions (primary and
  backup headers, CRC-valid).
- `test-mbr.img`: MBR with FAT16 and FAT12 partitions.
- `test-vectors.img`: fixed 128-sector cases used for corruption tests:
  bad header CRCs, bad entry CRC, overlapping GPT entries, out-of-range entry,
  bad GPT signature, entries beyond the device, overlapping MBR entries,
  MBR entry beyond the device, missing MBR signature, cyclic FAT chain,
  out-of-range FAT cluster, malformed FAT BPB, valid backup with corrupt
  primary, primary/backup disagreement.

## Testing

`partition tables (GPT/MBR)` self-test: valid GPT (3 partitions, primary and
backup, bounded child reads and boundary rejection), valid MBR (2 partitions),
all corruption cases return the expected error, backup fallback and
inconsistency reporting. Verified in all six boot configurations.

## Known limitations

- Extended MBR (EBR chain) partitions are not parsed.
- No partition creation, resizing or hotplug; the table is parsed on demand.
- GPT attributes are reported, not interpreted.
- Only 8 partitions per table are exposed.
