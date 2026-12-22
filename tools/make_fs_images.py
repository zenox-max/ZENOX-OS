#!/usr/bin/env python3
"""Deterministic ZenoxOS filesystem test fixtures.

Builds, from scratch (no external tools):
  build/test-gpt.img    GPT disk with FAT12, FAT16 and FAT32 partitions
  build/test-mbr.img    MBR disk with FAT16 and FAT12 partitions
  build/test-vectors.img  fixed-size "cases" used for corruption tests
                          (each case starts at CASE_SECTORS * index)

The kernel self-tests know the case indices and the file manifest below.
Existing images are only rewritten when --force is given.
"""
import argparse
import os
import struct
import zlib

SECTOR = 512
CASE_SECTORS = 128
CASE_COUNT = 19

GPT_TYPE_BASIC_DATA = bytes.fromhex("a2a0d0ebe5b9334487c068b6b72699c7")
GPT_TYPE_DISK = bytes.fromhex("e75f68d2dd3d4d49898b2a1c2a1f9c1b")  # arbitrary deterministic


def guid(seed):
    b = bytearray(16)
    v = seed * 0x9E3779B97F4A7C15 & 0xFFFFFFFFFFFFFFFF
    for i in range(16):
        b[i] = (v >> ((i % 8) * 8)) & 0xFF
        if i == 7:
            v = (v * 6364136223846793005 + 1442695040888963407) & 0xFFFFFFFFFFFFFFFF
    b[6] = (b[6] & 0x0F) | 0x40
    b[8] = (b[8] & 0x3F) | 0x80
    return bytes(b)


def lfn_checksum(name11):
    s = 0
    for b in name11:
        s = (((s & 1) << 7) + (s >> 1) + b) & 0xFF
    return s


def short_name_for(name, used):
    base, dot, ext = name.rpartition(".")
    if not dot:
        base, ext = name, ""
    valid = all(c.isalnum() or c in " _-$~!#%&'()@^`{}" for c in base + ext)
    if valid and base and len(base) <= 8 and len(ext) <= 3:
        cand = (base.upper().ljust(8) + ext.upper().ljust(3)).encode("ascii")
        if cand not in used:
            used.add(cand)
            return cand
    stem = "".join(c for c in base.upper() if c.isalnum()) or "FILE"
    for n in range(1, 100):
        cand = ("%s~%d" % (stem[:7], n)).ljust(8)[:8] + ext.upper().ljust(3)[:3]
        raw = cand.encode("ascii")
        if raw not in used:
            used.add(raw)
            return raw
    raise RuntimeError("cannot generate short name")


def reconstruct_short(raw):
    base = raw[:8].decode("ascii").rstrip()
    ext = raw[8:].decode("ascii").rstrip()
    return base + ("." + ext if ext else "")


class FatImage:
    def __init__(self, fat_type, total_sectors, spc=1, root_entries=None):
        self.type = fat_type
        self.bps = SECTOR
        self.spc = spc
        self.cluster_bytes = SECTOR * spc
        self.reserved = 1
        self.num_fats = 2
        self.root_entries = 512 if fat_type != 32 else 0
        if root_entries is not None:
            self.root_entries = root_entries
        self.total = total_sectors
        self.root_dir_sectors = (self.root_entries * 32 + SECTOR - 1) // SECTOR
        bits = 12 if fat_type == 12 else (16 if fat_type == 16 else 32)
        fat_size = 1
        while True:
            data = total_sectors - self.reserved - self.num_fats * fat_size - self.root_dir_sectors
            clusters = data // spc
            needed = ((clusters + 2) * bits + 7) // 8
            needed_sectors = (needed + SECTOR - 1) // SECTOR
            if needed_sectors <= fat_size:
                break
            fat_size = needed_sectors
        self.fat_size = fat_size
        self.data_start = self.reserved + self.num_fats * fat_size + self.root_dir_sectors
        self.cluster_count = (total_sectors - self.data_start) // spc
        self.img = bytearray(total_sectors * SECTOR)
        self.fat = [0] * (self.cluster_count + 2)
        self.next_cluster = 2
        self.children = {}   # dir path -> list of (name, attr, cluster, size)
        self.dirs = {"/": 0 if fat_type != 32 else None}
        if fat_type == 32:
            self.root_cluster = self.alloc(1)
            self.dirs["/"] = self.root_cluster
        else:
            self.root_cluster = 0
        self.used_names = {}

    def alloc(self, count):
        first = self.next_cluster
        if first + count > self.cluster_count + 2:
            raise RuntimeError("FAT image full")
        for i in range(count):
            self.fat[first + i] = first + i + 1 if i + 1 < count else 0x0FFFFFFF
        self.next_cluster += count
        return first

    def _parent(self, path):
        idx = path.rfind("/")
        return path[:idx] if idx > 0 else "/"

    def add_dir(self, path):
        if path in self.dirs:
            return
        self.add_dir(self._parent(path))
        cluster = self.alloc(1) if self.type != 32 or path != "/" else self.root_cluster
        self.dirs[path] = cluster
        name = path.rsplit("/", 1)[1]
        self.children.setdefault(self._parent(path), []).append((name, 0x10, cluster, 0))

    def add_file(self, path, data):
        self.add_dir(self._parent(path))
        count = max(1, (len(data) + self.cluster_bytes - 1) // self.cluster_bytes) if data else 0
        cluster = self.alloc(count) if count else 0
        for i in range(count):
            off = (self.data_start + (cluster + i - 2) * self.spc) * SECTOR
            chunk = data[i * self.cluster_bytes:(i + 1) * self.cluster_bytes]
            self.img[off:off + len(chunk)] = chunk
        self.children.setdefault(self._parent(path), []).append(
            (path.rsplit("/", 1)[1], 0x20, cluster, len(data)))

    def _short_entries(self, path, entries):
        out = []
        used = self.used_names.setdefault(path, set())
        for (name, attr, cluster, size) in entries:
            if name == ".":
                raw = b".          "
            elif name == "..":
                raw = b"..         "
            else:
                raw = short_name_for(name, used)
            display = name
            need_lfn = name not in (".", "..") and display.upper() != reconstruct_short(raw)
            if need_lfn:
                chars = [ord(c) for c in display] + [0]
                while len(chars) % 13:
                    chars.append(0xFFFF)
                n = len(chars) // 13
                csum = lfn_checksum(raw)
                for seq in range(n, 0, -1):
                    chunk = chars[(seq - 1) * 13:seq * 13]
                    e = bytearray(32)
                    e[0] = seq | (0x40 if seq == n else 0)
                    e[11] = 0x0F
                    e[13] = csum
                    for i, off in enumerate([1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30]):
                        e[off] = chunk[i] & 0xFF
                        e[off + 1] = chunk[i] >> 8
                    out.append(bytes(e))
            e = bytearray(32)
            e[0:11] = raw
            e[11] = attr
            struct.pack_into("<H", e, 26, cluster & 0xFFFF)
            if self.type == 32:
                struct.pack_into("<H", e, 20, (cluster >> 16) & 0xFFFF)
            struct.pack_into("<I", e, 28, size)
            out.append(bytes(e))
        return out

    def finalize(self):
        # directory contents
        for path, cluster in self.dirs.items():
            entries = []
            if path != "/":
                entries.append((".", 0x10, cluster, 0))
                entries.append(("..", 0x10, self.dirs[self._parent(path)], 0))
            entries.extend(sorted(self.children.get(path, []), key=lambda x: x[0]))
            short = self._short_entries(path, entries)
            data = b"".join(short)
            if self.type != 32 and path == "/":
                off = (self.reserved + self.num_fats * self.fat_size) * SECTOR
                self.img[off:off + len(data)] = data
            else:
                c = cluster
                pos = 0
                # extend the directory chain when its content outgrows it
                need = max(1, (len(data) + self.cluster_bytes - 1) // self.cluster_bytes)
                have = 1
                while self.fat[c] < 0x0FFFFFF0:
                    c = self.fat[c]
                    have += 1
                if have < need:
                    self.fat[c] = self.alloc(need - have)
                c = cluster
                while pos < len(data):
                    off = (self.data_start + (c - 2) * self.spc) * SECTOR
                    chunk = min(self.cluster_bytes, len(data) - pos)
                    self.img[off:off + chunk] = data[pos:pos + chunk]
                    pos += chunk
                    if pos < len(data):
                        c = self.fat[c]
                        if c >= 0x0FFFFFF0:
                            raise RuntimeError("directory cluster chain too short")
        self._write_fat()
        self._write_bpb()

    def _fat_bytes(self):
        out = bytearray()
        if self.type == 12:
            v = bytearray((self.cluster_count + 2) * 3 // 2 + 1)
            for i, val in enumerate(self.fat):
                if val >= 0x0FFFFFF8 and i >= 2:
                    val = 0xFFF
                o = i + i // 2
                if i & 1:
                    v[o] = (v[o] & 0x0F) | ((val << 4) & 0xF0)
                    v[o + 1] = (val >> 4) & 0xFF
                else:
                    v[o] = val & 0xFF
                    v[o + 1] = (v[o + 1] & 0xF0) | ((val >> 8) & 0x0F)
            out = v
        elif self.type == 16:
            for i, val in enumerate(self.fat):
                if val >= 0x0FFFFFF8 and i >= 2:
                    val = 0xFFFF
                out += struct.pack("<H", val & 0xFFFF)
        else:
            for i, val in enumerate(self.fat):
                if val >= 0x0FFFFFF8 and i >= 2:
                    val = 0x0FFFFFFF
                out += struct.pack("<I", val & 0x0FFFFFFF)
        return bytes(out)

    def _write_fat(self):
        data = self._fat_bytes()
        for f in range(self.num_fats):
            off = (self.reserved + f * self.fat_size) * SECTOR
            self.img[off:off + len(data)] = data

    def _write_bpb(self):
        b = self.img
        b[0:3] = b"\xEB\x3C\x90"
        b[3:11] = b"ZENOX   "
        struct.pack_into("<H", b, 11, self.bps)
        b[13] = self.spc
        struct.pack_into("<H", b, 14, self.reserved)
        b[16] = self.num_fats
        struct.pack_into("<H", b, 17, self.root_entries)
        total16 = self.total if self.total < 0x10000 else 0
        struct.pack_into("<H", b, 19, total16)
        b[21] = 0xF8
        struct.pack_into("<H", b, 22, self.fat_size if self.type != 32 else 0)
        struct.pack_into("<H", b, 24, 32)
        struct.pack_into("<H", b, 26, 2)
        struct.pack_into("<I", b, 28, 0)
        struct.pack_into("<I", b, 32, self.total if self.total >= 0x10000 else 0)
        if self.type == 32:
            struct.pack_into("<I", b, 36, self.fat_size)
            struct.pack_into("<H", b, 40, 0)
            struct.pack_into("<H", b, 42, 0)
            struct.pack_into("<I", b, 44, self.root_cluster)
            struct.pack_into("<H", b, 48, 1)
            struct.pack_into("<H", b, 50, 6)
            b[64] = 0x80
            b[66] = 0x29
            struct.pack_into("<I", b, 67, 0x5A4E4F58)
            b[71:82] = b"ZENOX      "
            b[82:90] = b"FAT32   "
        else:
            b[36] = 0x80
            b[38] = 0x29
            struct.pack_into("<I", b, 39, 0x5A4E4F58)
            b[43:54] = b"ZENOX      "
            b[54:62] = b"FAT16   " if self.type == 16 else b"FAT12   "
        b[510:512] = b"\x55\xAA"

    def save(self):
        self.finalize()
        return bytes(self.img)


# ---------------------------------------------------------------------------
# Disk assembly
# ---------------------------------------------------------------------------
def write_gpt_disk(path, partitions, disk_sectors):
    img = bytearray(disk_sectors * SECTOR)
    mbr = bytearray(SECTOR)
    mbr[446 + 4] = 0xEE
    struct.pack_into("<I", mbr, 446 + 8, 1)
    struct.pack_into("<I", mbr, 446 + 12, min(disk_sectors - 1, 0xFFFFFFFF))
    mbr[510:512] = b"\x55\xAA"
    img[0:SECTOR] = mbr

    entries = bytearray(128 * 128)
    for i, (start, end, name, data) in enumerate(partitions):
        off = i * 128
        entries[off:off + 16] = GPT_TYPE_BASIC_DATA
        entries[off + 16:off + 32] = guid(i + 1)
        struct.pack_into("<Q", entries, off + 32, start)
        struct.pack_into("<Q", entries, off + 40, end)
        struct.pack_into("<Q", entries, off + 48, 0)
        enc = name.encode("utf-16-le")[:72]
        entries[off + 56:off + 56 + len(enc)] = enc
    entries_crc = zlib.crc32(entries) & 0xFFFFFFFF

    def header(my_lba, alt_lba, entries_lba):
        h = bytearray(92)
        h[0:8] = b"EFI PART"
        struct.pack_into("<I", h, 8, 0x00010000)
        struct.pack_into("<I", h, 12, 92)
        struct.pack_into("<Q", h, 24, my_lba)
        struct.pack_into("<Q", h, 32, alt_lba)
        struct.pack_into("<Q", h, 40, 34)
        struct.pack_into("<Q", h, 48, disk_sectors - 34)
        h[56:72] = guid(0xABCD)
        struct.pack_into("<Q", h, 72, entries_lba)
        struct.pack_into("<I", h, 80, 128)
        struct.pack_into("<I", h, 84, 128)
        struct.pack_into("<I", h, 88, entries_crc)
        struct.pack_into("<I", h, 16, zlib.crc32(h) & 0xFFFFFFFF)
        return bytes(h)

    img[1 * SECTOR:1 * SECTOR + 92] = header(1, disk_sectors - 1, 2)
    img[2 * SECTOR:2 * SECTOR + len(entries)] = entries
    img[(disk_sectors - 33) * SECTOR:(disk_sectors - 33) * SECTOR + len(entries)] = entries
    img[(disk_sectors - 1) * SECTOR:(disk_sectors - 1) * SECTOR + 92] = header(disk_sectors - 1, 1, disk_sectors - 33)

    for start, end, name, data in partitions:
        img[start * SECTOR:(start + len(data) // SECTOR) * SECTOR] = data
    with open(path, "wb") as f:
        f.write(img)


def write_mbr_disk(path, partitions, disk_sectors):
    img = bytearray(disk_sectors * SECTOR)
    mbr = bytearray(SECTOR)
    for i, (start, count, ptype, data) in enumerate(partitions):
        off = 446 + i * 16
        mbr[off] = 0x80 if i == 0 else 0
        mbr[off + 4] = ptype
        struct.pack_into("<I", mbr, off + 8, start)
        struct.pack_into("<I", mbr, off + 12, count)
        img[start * SECTOR:start * SECTOR + len(data)] = data
    mbr[510:512] = b"\x55\xAA"
    img[0:SECTOR] = mbr
    with open(path, "wb") as f:
        f.write(img)


def case_offset(index):
    return index * CASE_SECTORS * SECTOR


def write_vectors(path):
    total = CASE_COUNT * CASE_SECTORS * SECTOR
    img = bytearray(total)

    def put(index, data, sectors=CASE_SECTORS):
        off = case_offset(index)
        img[off:off + len(data)] = data
        return off, sectors

    # 0: GPT with a corrupt header CRC
    tmp = os.path.join(os.path.dirname(path), "_case.img")
    write_gpt_disk(tmp, [(40, 60, "p", b"\x00" * 512)], CASE_SECTORS)
    g = bytearray(open(tmp, "rb").read())
    g[1 * SECTOR + 20] ^= 0xFF
    g[(CASE_SECTORS - 1) * SECTOR + 20] ^= 0xFF
    put(0, g)

    # 1: GPT with a corrupt entries CRC
    write_gpt_disk(tmp, [(40, 60, "p", b"\x00" * 512)], CASE_SECTORS)
    g = bytearray(open(tmp, "rb").read())
    g[2 * SECTOR + 10] ^= 0xFF
    g[(CASE_SECTORS - 33) * SECTOR + 10] ^= 0xFF
    put(1, g)

    # 2: GPT with overlapping entries
    write_gpt_disk(tmp, [(40, 60, "a", b"\x00" * 512), (50, 70, "b", b"\x00" * 512)], CASE_SECTORS)
    put(2, open(tmp, "rb").read())

    # 3: GPT entry beyond the usable range
    write_gpt_disk(tmp, [(40, CASE_SECTORS + 10, "p", b"\x00" * 512)], CASE_SECTORS)
    put(3, open(tmp, "rb").read())

    # 4: GPT with a bad signature
    write_gpt_disk(tmp, [(40, 60, "p", b"\x00" * 512)], CASE_SECTORS)
    g = bytearray(open(tmp, "rb").read())
    g[1 * SECTOR:1 * SECTOR + 8] = b"BAD PART"
    g[(CASE_SECTORS - 1) * SECTOR:(CASE_SECTORS - 1) * SECTOR + 8] = b"BAD PART"
    put(4, g)

    # 5: GPT entries_lba beyond the device
    write_gpt_disk(tmp, [(40, 60, "p", b"\x00" * 512)], CASE_SECTORS)
    g = bytearray(open(tmp, "rb").read())
    for lba in (1, CASE_SECTORS - 1):
        struct.pack_into("<Q", g, lba * SECTOR + 72, 100000)
        struct.pack_into("<I", g, lba * SECTOR + 16, 0)
        struct.pack_into("<I", g, lba * SECTOR + 16,
                         zlib.crc32(g[lba * SECTOR:lba * SECTOR + 92]) & 0xFFFFFFFF)
    put(5, g)

    # 6: MBR with overlapping entries
    write_mbr_disk(tmp, [(10, 40, 0x06, b""), (30, 40, 0x06, b"")], CASE_SECTORS)
    put(6, open(tmp, "rb").read())

    # 7: MBR entry beyond the device
    write_mbr_disk(tmp, [(64, CASE_SECTORS * 4, 0x06, b"")], CASE_SECTORS)
    put(7, open(tmp, "rb").read())

    # 8: MBR without the 0x55AA signature
    write_mbr_disk(tmp, [(64, 100, 0x06, b"")], CASE_SECTORS)
    g = bytearray(open(tmp, "rb").read())
    g[510:512] = b"\x00\x00"
    put(8, g)

    # 9: FAT12 with a cyclic cluster chain (file's cluster points to itself)
    f = FatImage(12, 128)
    f.add_file("/CYCLE.TXT", b"x" * 600)
    fat = bytearray(f.save())
    first = f.children["/"][0][2]
    off = (f.reserved) * SECTOR
    o = first + first // 2
    if first & 1:
        fat[off + o] = (fat[off + o] & 0x0F) | 0x10
        fat[off + o + 1] = 0x00
    else:
        fat[off + o] = first & 0xFF
        fat[off + o + 1] = (fat[off + o + 1] & 0xF0) | ((first >> 8) & 0x0F)
    put(9, fat[:CASE_SECTORS * SECTOR])

    # 10: FAT12 file pointing at an out-of-range cluster
    f = FatImage(12, 128)
    f.add_file("/BAD.TXT", b"y" * 600)
    fat = bytearray(f.save())
    first = f.children["/"][0][2]
    off = f.reserved * SECTOR
    o = first + first // 2
    bad = 0x700
    if first & 1:
        fat[off + o] = (fat[off + o] & 0x0F) | ((bad << 4) & 0xF0)
        fat[off + o + 1] = (bad >> 4) & 0xFF
    else:
        fat[off + o] = bad & 0xFF
        fat[off + o + 1] = (fat[off + o + 1] & 0xF0) | ((bad >> 8) & 0x0F)
    put(10, fat[:CASE_SECTORS * SECTOR])

    # 11: malformed BPB (zero bytes per sector)
    f = FatImage(12, 128)
    f.add_file("/X.TXT", b"z")
    fat = bytearray(f.save())
    fat[11] = 0
    fat[12] = 0
    put(11, fat[:CASE_SECTORS * SECTOR])

    # 12: valid backup GPT, corrupt primary
    write_gpt_disk(tmp, [(40, 60, "p", b"\x00" * 512)], CASE_SECTORS)
    g = bytearray(open(tmp, "rb").read())
    g[1 * SECTOR + 16] ^= 0xFF
    put(12, g)

    # 14: small FAT12 with a 16-entry fixed root, already mostly full
    f = FatImage(12, 128, root_entries=16)
    for i in range(12):
        f.add_file("/F%02d.TXT" % i, b"a")
    put(14, f.save())

    # 15: FAT12 with a broken LFN checksum
    f = FatImage(12, 128)
    f.add_file("/A Long Broken Name.txt", b"lfn")
    fat = bytearray(f.save())
    root_off = (f.reserved + f.num_fats * f.fat_size) * SECTOR
    for off in range(root_off, root_off + 512, 32):
        if fat[off + 11] == 0x0F:
            fat[off + 13] ^= 0xFF
            break
    put(15, fat[:CASE_SECTORS * SECTOR])

    # 16: orphan cluster (allocated in the FAT, referenced by nothing)
    f = FatImage(12, 128)
    f.add_file("/A.TXT", b"abc")
    f.fat[f.next_cluster] = 0xFFF
    put(16, f.save())

    # 17: cross-linked chains (B points into A's chain)
    f = FatImage(12, 128)
    f.add_file("/A.TXT", b"a" * 600)
    f.add_file("/B.TXT", b"b" * 600)
    a_first = f.children["/"][0][2]
    b_first = f.children["/"][1][2]
    f.fat[b_first] = a_first
    put(17, f.save())

    # 18: the two FAT copies disagree
    f = FatImage(12, 128)
    f.add_file("/A.TXT", b"abc")
    fat = bytearray(f.save())
    fat[(f.reserved + f.fat_size) * SECTOR + 10] ^= 0xFF
    put(18, fat[:CASE_SECTORS * SECTOR])

    # 13: primary and backup GPT disagree
    write_gpt_disk(tmp, [(40, 60, "p", b"\x00" * 512)], CASE_SECTORS)
    g = bytearray(open(tmp, "rb").read())
    last = CASE_SECTORS - 1
    backup_entries = CASE_SECTORS - 33
    g[backup_entries * SECTOR + 40] ^= 0xFF  # both copies stay valid, but disagree
    new_crc = zlib.crc32(g[backup_entries * SECTOR:(backup_entries + 32) * SECTOR]) & 0xFFFFFFFF
    struct.pack_into("<I", g, last * SECTOR + 88, new_crc)
    struct.pack_into("<I", g, last * SECTOR + 16, 0)
    struct.pack_into("<I", g, last * SECTOR + 16, zlib.crc32(g[last * SECTOR:last * SECTOR + 92]) & 0xFFFFFFFF)
    put(13, g)

    os.remove(tmp)
    with open(path, "wb") as fh:
        fh.write(img)


# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------
def build_all(build_dir, force=False):
    os.makedirs(build_dir, exist_ok=True)
    gpt_path = os.path.join(build_dir, "test-gpt.img")
    mbr_path = os.path.join(build_dir, "test-mbr.img")
    vec_path = os.path.join(build_dir, "test-vectors.img")
    if not force and all(os.path.exists(p) for p in (gpt_path, mbr_path, vec_path)):
        return False

    def fat_image(kind, sectors):
        f = FatImage(kind, sectors)
        f.add_file("/HELLO.TXT", ("Hello from FAT%d!\n" % kind).encode())
        f.add_file("/DIR1/NESTED.TXT", ("nested %d\n" % kind).encode())
        f.add_file("/EMPTY.TXT", b"")
        f.add_file("/A Long File Name.txt", ("long %d\n" % kind).encode())
        f.add_file("/BIG.BIN", bytes(((i * 7 + 3) & 0xFF) for i in range(5000)))
        # Executables for the VFS-loading tests (built before fixtures are made).
        root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
        for exe in ("hello.elf", "init.elf", "args.elf", "libtest.elf", "shell.elf", "cat.elf", "inptest.elf", "shmtest.elf", "compositor.elf", "surftest.elf", "winclient.elf", "desktop.elf"):
            exe_path = os.path.join(root, "build", "user", exe)
            if os.path.exists(exe_path):
                with open(exe_path, "rb") as fh:
                    f.add_file("/" + exe.upper(), fh.read())
        return f.save()

    fat12 = fat_image(12, 2880)                             # 1.44 MiB
    fat16 = fat_image(16, 16384)                            # 8 MiB
    fat32 = fat_image(32, 69632)                            # 34 MiB

    p1 = 2048
    p2 = p1 + 2880 + 8
    p3 = p2 + 16384 + 8
    disk = p3 + 69632 + 40
    write_gpt_disk(gpt_path, [
        (p1, p1 + 2880 - 1, "fat12", fat12),
        (p2, p2 + 16384 - 1, "fat16", fat16),
        (p3, p3 + 69632 - 1, "fat32", fat32),
    ], disk)

    q1 = 2048
    q2 = q1 + 16384 + 8
    write_mbr_disk(mbr_path, [
        (q1, 16384, 0x06, fat16),
        (q2, 2880, 0x01, fat12),
    ], q2 + 2880 + 8)

    write_vectors(vec_path)
    return True


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--build-dir", default="build")
    ap.add_argument("--force", action="store_true")
    args = ap.parse_args()
    if build_all(args.build_dir, args.force):
        print("filesystem fixtures written to", args.build_dir)
    else:
        print("filesystem fixtures already exist (use --force to regenerate)")


if __name__ == "__main__":
    main()
