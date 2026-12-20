#!/usr/bin/env python3
"""Create the ZenoxOS test disk image (raw format, deterministic pattern).

The first PATTERN_SECTORS sectors contain
    byte(lba, off) = (lba * 37 + off) & 0xFF
and the rest of the image is zero. The kernel verifies the pattern on read and
uses the last 64 sectors as scratch space for write tests.

Existing images are never overwritten unless --force is given: attaching a
disk is an ordinary operation, reinitializing one is explicit.
"""
import argparse
import os

SECTOR = 512
DEFAULT_SECTORS = 16384  # 8 MiB
PATTERN_SECTORS = 8


def pattern_byte(lba, off):
    return (lba * 37 + off) & 0xFF


def create_image(path, sectors=DEFAULT_SECTORS, force=False):
    """Returns True when a new image was written."""
    if os.path.exists(path) and not force:
        return False
    img = bytearray(sectors * SECTOR)
    for lba in range(min(PATTERN_SECTORS, sectors)):
        base = lba * SECTOR
        for off in range(SECTOR):
            img[base + off] = pattern_byte(lba, off)
    tmp = path + ".tmp"
    with open(tmp, "wb") as f:
        f.write(img)
    os.replace(tmp, path)
    return True


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--output", default=os.path.join("build", "test-disk.img"))
    ap.add_argument("--sectors", type=int, default=DEFAULT_SECTORS)
    ap.add_argument("--force", action="store_true",
                    help="reinitialize an existing image (explicit blank-disk initialization)")
    args = ap.parse_args()
    os.makedirs(os.path.dirname(os.path.abspath(args.output)), exist_ok=True)
    if create_image(args.output, args.sectors, args.force):
        print("initialized disk image %s (%d sectors, %d bytes)"
              % (args.output, args.sectors, args.sectors * SECTOR))
    else:
        print("disk image %s already exists - attaching it unchanged (use --force to reinitialize)"
              % args.output)


if __name__ == "__main__":
    main()
