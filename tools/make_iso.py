#!/usr/bin/env python3
"""Build a UEFI-bootable ISO for ZenoxOS without external tools.

The ISO contains:
  - a FAT12/16 boot image sized to the ESP tree (EFI/BOOT/BOOTX64.EFI); the
    FAT type follows the cluster count
  - an El Torito no-emulation boot entry with platform id 0xEF (UEFI),
  - a minimal ISO9660 filesystem mirroring the ESP files.

Usage: python tools/make_iso.py [--esp DIR] [--output FILE] [--timestamp EPOCH]
"""
import argparse
import datetime
import os
import struct
import sys

ISO_SECTOR = 2048
FAT_SECTOR = 512


# --------------------------------------------------------------------------
# FAT boot image, sized to its contents (FAT12 below 4085 clusters, FAT16
# above - the type follows the FAT specification's own cluster-count rule).
# --------------------------------------------------------------------------
class FatImage:
    def __init__(self, total_sectors, root_entries=16, sectors_per_cluster=1,
                 timestamp=0):
        self.bs = FAT_SECTOR
        self.spc = sectors_per_cluster
        self.reserved = 1
        self.num_fats = 2
        self.root_entries = root_entries
        self.total = total_sectors
        self.root_sectors = (root_entries * 32 + self.bs - 1) // self.bs

        fat_sectors = 1
        while True:
            data_sectors = self.total - self.reserved - self.num_fats * fat_sectors - self.root_sectors
            clusters = data_sectors // self.spc
            if clusters < 2:
                raise ValueError("image too small")
            bits = 12 if clusters < 4085 else 16
            needed = ((clusters + 2) * bits + 7) // 8
            needed = (needed + self.bs - 1) // self.bs
            if needed <= fat_sectors:
                break
            fat_sectors = needed
        self.fat_sectors = fat_sectors
        self.data_start = self.reserved + self.num_fats * fat_sectors + self.root_sectors
        self.clusters = (self.total - self.data_start) // self.spc
        self.type = 12 if self.clusters < 4085 else 16
        self.eoc = 0xFFF if self.type == 12 else 0xFFFF

        self.img = bytearray(self.total * self.bs)
        self.fat = [0] * (self.clusters + 2)
        if self.type == 12:
            self.fat[0] = 0xFF8
            self.fat[1] = 0xFFF
        else:
            self.fat[0] = 0xFFF8
            self.fat[1] = 0xFFFF
        self.next_cluster = 2
        self.timestamp = timestamp

    # -- low level ---------------------------------------------------------
    def _offset(self, cluster):
        return (self.data_start + (cluster - 2) * self.spc) * self.bs

    def alloc(self, count=1):
        first = self.next_cluster
        if count < 1 or first + count > self.clusters + 2:
            raise ValueError("FAT image is full")
        self.next_cluster += count
        for i in range(count):
            self.fat[first + i] = first + i + 1 if i + 1 < count else self.eoc
        return first

    def write_chain(self, first_cluster, data):
        cluster_bytes = self.spc * self.bs
        count = max(1, (len(data) + cluster_bytes - 1) // cluster_bytes)
        c = first_cluster
        for i in range(count):
            off = self._offset(c)
            chunk = data[i * cluster_bytes:(i + 1) * cluster_bytes]
            self.img[off:off + len(chunk)] = chunk
            c = self.fat[c]

    # -- directory entries -------------------------------------------------
    def _dos_datetime(self):
        dt = datetime.datetime.fromtimestamp(self.timestamp)
        date = ((dt.year - 1980) << 9) | (dt.month << 5) | dt.day
        time = (dt.hour << 11) | (dt.minute << 5) | (dt.second // 2)
        return date, time

    def entry(self, name11, attr, cluster, size):
        date, time = self._dos_datetime()
        e = bytearray(32)
        e[0:11] = name11
        e[11] = attr
        struct.pack_into("<H", e, 14, time)   # creation time
        struct.pack_into("<H", e, 16, date)   # creation date
        struct.pack_into("<H", e, 18, date)   # access date
        struct.pack_into("<H", e, 22, time)   # write time
        struct.pack_into("<H", e, 24, date)   # write date
        struct.pack_into("<H", e, 26, cluster & 0xFFFF)
        struct.pack_into("<I", e, 28, size)
        return bytes(e)

    @staticmethod
    def short_name(name):
        if "." in name:
            base, ext = name.rsplit(".", 1)
        else:
            base, ext = name, ""
        if not base or len(base) > 8 or len(ext) > 3:
            raise ValueError("only 8.3 FAT names are supported: %r" % name)
        return (base.upper().ljust(8) + ext.upper().ljust(3)).encode("ascii")

    # -- finalize ----------------------------------------------------------
    def _fat_bytes(self):
        if self.type == 16:
            return b"".join(struct.pack("<H", v) for v in self.fat)
        out = bytearray((len(self.fat) * 3) // 2 + 1)
        for i, val in enumerate(self.fat):
            o = i + i // 2
            if i & 1:
                out[o] = (out[o] & 0x0F) | ((val << 4) & 0xF0)
                out[o + 1] = (val >> 4) & 0xFF
            else:
                out[o] = val & 0xFF
                out[o + 1] = (out[o + 1] & 0xF0) | ((val >> 8) & 0x0F)
        return bytes(out)

    def finish(self):
        root_off = (self.reserved + self.num_fats * self.fat_sectors) * self.bs
        self.img[root_off:root_off + len(self.root)] = self.root
        fat_bytes = self._fat_bytes()
        for i in range(self.num_fats):
            off = (self.reserved + i * self.fat_sectors) * self.bs
            self.img[off:off + len(fat_bytes)] = fat_bytes

        bs = bytearray(self.bs)
        bs[0:3] = b"\xEB\x3C\x90"
        bs[3:11] = b"ZENOX   "
        bpb = struct.pack(
            "<HBHBHHBHHHII",
            self.bs, self.spc, self.reserved, self.num_fats, self.root_entries,
            self.total if self.total < 0x10000 else 0, 0xF8, self.fat_sectors,
            32, 2, 0, self.total,
        )
        bs[11:11 + len(bpb)] = bpb
        off = 11 + len(bpb)
        bs[off] = 0x80         # drive number
        bs[off + 1] = 0
        bs[off + 2] = 0x29     # extended boot signature
        struct.pack_into("<I", bs, off + 3, 0x5A4E4F58)  # volume serial
        bs[off + 7:off + 18] = b"ZENOX      "
        bs[off + 18:off + 26] = b"FAT12   " if self.type == 12 else b"FAT16   "
        bs[510:512] = b"\x55\xAA"
        self.img[0:self.bs] = bs
        return bytes(self.img)


def plan_fat_image(files):
    """Total 512-byte sectors and root-entry count needed for `files`."""
    dirs = set()
    for rel, _data in files:
        parts = rel.replace("\\", "/").split("/")
        for i in range(1, len(parts)):
            dirs.add("/".join(parts[:i]))
    root_items = sum(1 for rel, _ in files if "/" not in rel) + \
        sum(1 for d in dirs if "/" not in d)
    payload = sum(max(1, (len(data) + FAT_SECTOR - 1) // FAT_SECTOR) for _, data in files)
    need = payload + len(dirs) + 8  # clusters, with slack for future growth
    root_entries = max(16, ((root_items + 8 + 15) // 16) * 16)

    total = need + 16
    for _ in range(64):
        root_sectors = (root_entries * 32 + FAT_SECTOR - 1) // FAT_SECTOR
        fat_sectors = 1
        while True:
            clusters = total - 1 - 2 * fat_sectors - root_sectors
            if clusters < 2:
                clusters = 2
            bits = 12 if clusters < 4085 else 16
            needed = ((clusters + 2) * bits + 7) // 8
            needed = (needed + FAT_SECTOR - 1) // FAT_SECTOR
            if needed <= fat_sectors:
                break
            fat_sectors = needed
        clusters = total - 1 - 2 * fat_sectors - root_sectors
        if clusters >= need:
            return total, root_entries
        total += need - clusters + 2
    raise ValueError("cannot size the FAT boot image")


def build_fat_image(files, timestamp):
    """files: list of (relative path, bytes) with 8.3 names."""
    total, root_entries = plan_fat_image(files)
    fat = FatImage(total_sectors=total, root_entries=root_entries, timestamp=timestamp)

    tree = {}
    for rel, data in files:
        parts = rel.replace("\\", "/").split("/")
        node = tree
        for p in parts[:-1]:
            node = node.setdefault(p, {})
        node[parts[-1]] = data

    # Allocate one cluster for every directory and a chain for every file.
    dir_clusters = {}

    def walk(node, prefix, parent_cluster):
        for name, child in sorted(node.items()):
            if isinstance(child, dict):
                c = fat.alloc(1)
                dir_clusters[prefix + name] = (c, parent_cluster)
                walk(child, prefix + name + "/", c)

    walk(tree, "", 0)

    file_entries = {}
    for rel, data in files:
        rel = rel.replace("\\", "/")
        parent, name = rel.rsplit("/", 1) if "/" in rel else ("", rel)
        count = max(1, (len(data) + fat.bs - 1) // fat.bs)
        c = fat.alloc(count)
        fat.write_chain(c, data)
        file_entries.setdefault(parent, []).append((name, c, len(data)))

    # Root directory area.
    fat.root = bytearray(fat.root_sectors * fat.bs)
    root_pos = 0
    for name, (cluster, _parent) in sorted(dir_clusters.items()):
        if "/" not in name:
            e = fat.entry(fat.short_name(name), 0x10, cluster, 0)
            fat.root[root_pos:root_pos + 32] = e
            root_pos += 32
    for name, c, size in sorted(file_entries.get("", [])):
        e = fat.entry(fat.short_name(name), 0x20, c, size)
        fat.root[root_pos:root_pos + 32] = e
        root_pos += 32

    # Subdirectories.
    for path, (cluster, parent_cluster) in dir_clusters.items():
        content = bytearray()
        content += fat.entry(b".          ", 0x10, cluster, 0)
        content += fat.entry(b"..         ", 0x10, parent_cluster, 0)
        for name, (c, _p) in sorted(dir_clusters.items()):
            if name.rsplit("/", 1)[0] == path and "/" in name:
                content += fat.entry(fat.short_name(name.rsplit("/", 1)[1]), 0x10, c, 0)
        for name, c, size in sorted(file_entries.get(path, [])):
            content += fat.entry(fat.short_name(name), 0x20, c, size)
        if len(content) > fat.spc * fat.bs:
            raise ValueError("directory %r does not fit in one cluster" % path)
        off = fat._offset(cluster)
        fat.img[off:off + len(content)] = content

    return fat.finish()


# --------------------------------------------------------------------------
# ISO9660
# --------------------------------------------------------------------------
def both16(v):
    return struct.pack("<H", v) + struct.pack(">H", v)


def both32(v):
    return struct.pack("<I", v) + struct.pack(">I", v)


def iso_datetime(ts):
    dt = datetime.datetime.fromtimestamp(ts)
    return ("%04d%02d%02d%02d%02d%02d" % (dt.year, dt.month, dt.day, dt.hour,
                                         dt.minute, dt.second)).encode("ascii") + b"\x00\x00"


def dir_timestamp(ts):
    dt = datetime.datetime.fromtimestamp(ts)
    return bytes([dt.year - 1900, dt.month, dt.day, dt.hour, dt.minute, dt.second, 0])


def pad(text, size):
    b = text.encode("ascii") if isinstance(text, str) else text
    return b[:size].ljust(size, b" ")


def dir_record(name, extent, size, is_dir, ts):
    n = len(name)
    length = 33 + n
    if length % 2:
        length += 1
    rec = bytearray(length)
    rec[0] = length
    rec[2:10] = both32(extent)
    rec[10:18] = both32(size)
    rec[18:25] = dir_timestamp(ts)
    rec[25] = 0x02 if is_dir else 0x00
    rec[28:32] = both16(1)
    rec[32] = n
    rec[33:33 + n] = name
    return bytes(rec)


def pack_directory(records):
    out = bytearray()
    for rec in records:
        if len(out) % ISO_SECTOR + len(rec) > ISO_SECTOR:
            out += b"\x00" * (ISO_SECTOR - len(out) % ISO_SECTOR)
        out += rec
    if len(out) > ISO_SECTOR:
        raise ValueError("directory does not fit in one ISO sector")
    return bytes(out).ljust(ISO_SECTOR, b"\x00")


def path_table(dirs, little):
    out = bytearray()
    for name, extent, parent in dirs:
        e = bytearray([len(name), 0])
        e += struct.pack("<I" if little else ">I", extent)
        e += struct.pack("<H" if little else ">H", parent)
        e += name
        if len(e) % 2:
            e.append(0)
        out += e
    return bytes(out)


def build_iso(files, fat_image, timestamp, volume_id="ZENOX"):
    # Directory tree of the ISO filesystem.
    tree = {}
    for rel, data in files:
        parts = rel.replace("\\", "/").split("/")
        node = tree
        for p in parts[:-1]:
            node = node.setdefault(p, {})
        node[parts[-1]] = len(data)

    dirs = [("", b"\x00", 1)]  # (path, name, parent index)
    order = [""]

    def collect(prefix):
        node = tree
        for p in prefix.split("/") if prefix else []:
            node = node[p]
        for name, child in sorted(node.items()):
            if isinstance(child, dict):
                path = prefix + "/" + name if prefix else name
                parent_idx = order.index(prefix) + 1 if prefix else 1
                dirs.append((path, name.upper().encode("ascii"), parent_idx))
                order.append(path)
                collect(path)

    collect("")

    # Layout: 16 system sectors, 3 descriptors, 2 path tables, dirs, file, catalog, FAT.
    lba = 16
    pvd_lba = lba; lba += 1
    boot_lba = lba; lba += 1
    term_lba = lba; lba += 1
    path_l_lba = lba; lba += 1
    path_m_lba = lba; lba += 1
    dir_lbas = {}
    for path, _name, _parent in dirs:
        dir_lbas[path] = lba
        lba += 1
    file_lbas = {}
    for rel, data in files:
        file_lbas[rel] = lba
        lba += max(1, (len(data) + ISO_SECTOR - 1) // ISO_SECTOR)
    catalog_lba = lba; lba += 1
    fat_lba = lba; lba += (len(fat_image) + ISO_SECTOR - 1) // ISO_SECTOR
    total = lba

    iso = bytearray(total * ISO_SECTOR)

    def put(lba_, data):
        iso[lba_ * ISO_SECTOR:lba_ * ISO_SECTOR + len(data)] = data

    # Path tables (same entries, different endianness).
    pt_dirs = [(name, dir_lbas[path], parent) for path, name, parent in dirs]
    pt_l = path_table(pt_dirs, True)
    pt_m = path_table(pt_dirs, False)
    put(path_l_lba, pt_l)
    put(path_m_lba, pt_m)

    # Directories, deepest content first (extents are already assigned).
    for path, _name, _parent in dirs:
        records = []
        if path:
            parent = path.rsplit("/", 1)[0] if "/" in path else ""
            records.append(dir_record(b"\x00", dir_lbas[path], ISO_SECTOR, True, timestamp))
            records.append(dir_record(b"\x01", dir_lbas[parent] if parent else dir_lbas[""],
                                      ISO_SECTOR, True, timestamp))
        else:
            records.append(dir_record(b"\x00", dir_lbas[""], ISO_SECTOR, True, timestamp))
            records.append(dir_record(b"\x01", dir_lbas[""], ISO_SECTOR, True, timestamp))
        node = tree
        for p in path.split("/") if path else []:
            node = node[p]
        for name, child in sorted(node.items()):
            child_path = path + "/" + name if path else name
            if isinstance(child, dict):
                records.append(dir_record(name.upper().encode("ascii"), dir_lbas[child_path],
                                          ISO_SECTOR, True, timestamp))
            else:
                records.append(dir_record((name + ";1").upper().encode("ascii"),
                                          file_lbas[child_path], child, False, timestamp))
        put(dir_lbas[path], pack_directory(records))

    for rel, data in files:
        put(file_lbas[rel], data)

    # Primary Volume Descriptor.
    root_rec = dir_record(b"\x00", dir_lbas[""], ISO_SECTOR, True, timestamp)
    pvd = bytearray(ISO_SECTOR)
    pvd[0] = 1
    pvd[1:6] = b"CD001"
    pvd[6] = 1
    pvd[8:40] = pad("ZENOX", 32)
    pvd[40:72] = pad(volume_id, 32)
    pvd[80:88] = both32(total)
    pvd[120:124] = both16(1)
    pvd[124:128] = both16(1)
    pvd[128:132] = both16(ISO_SECTOR)
    pvd[132:140] = both32(len(pt_l))
    pvd[140:144] = struct.pack("<I", path_l_lba)
    pvd[148:152] = struct.pack(">I", path_m_lba)
    pvd[156:190] = root_rec
    pvd[190:318] = pad("ZENOX", 128)
    pvd[318:446] = pad("ZENOX", 128)
    pvd[446:574] = pad("ZENOX", 128)
    pvd[574:702] = pad("ZENOX OS", 128)
    pvd[702:739] = pad("", 37)
    pvd[739:776] = pad("", 37)
    pvd[776:813] = pad("", 37)
    stamp = iso_datetime(timestamp)
    pvd[813:830] = stamp
    pvd[830:847] = stamp
    pvd[847:864] = pad("", 17)
    pvd[864:881] = stamp
    pvd[881] = 1
    put(pvd_lba, pvd)

    # El Torito boot record volume descriptor.
    br = bytearray(ISO_SECTOR)
    br[0] = 0
    br[1:6] = b"CD001"
    br[6] = 1
    br[7:39] = pad("EL TORITO SPECIFICATION", 32)
    br[71:75] = struct.pack("<I", catalog_lba)
    put(boot_lba, br)

    # Volume descriptor set terminator.
    term = bytearray(ISO_SECTOR)
    term[0] = 255
    term[1:6] = b"CD001"
    term[6] = 1
    put(term_lba, term)

    # El Torito boot catalog: validation entry (UEFI platform) + default entry.
    catalog = bytearray(ISO_SECTOR)
    validation = bytearray(32)
    validation[0] = 0x01
    validation[1] = 0xEF  # UEFI platform
    validation[4:28] = b"ZENOX UEFI BOOT".ljust(24, b"\x00")
    validation[30:32] = b"\x55\xAA"
    checksum = 0
    for i in range(0, 32, 2):
        checksum = (checksum + struct.unpack("<H", validation[i:i + 2])[0]) & 0xFFFF
    struct.pack_into("<H", validation, 28, (-checksum) & 0xFFFF)
    catalog[0:32] = validation

    entry = bytearray(32)
    entry[0] = 0x88                      # bootable
    entry[1] = 0x00                      # no emulation
    struct.pack_into("<H", entry, 6, (len(fat_image) + 511) // 512)
    struct.pack_into("<I", entry, 8, fat_lba)
    catalog[32:64] = entry
    put(catalog_lba, catalog)

    put(fat_lba, fat_image)
    return bytes(iso)


# --------------------------------------------------------------------------
def collect_esp(esp):
    files = []
    for base, _dirs, names in os.walk(esp):
        for name in sorted(names):
            if name == "NVVARS":
                continue  # firmware scratch file written into the FAT directory by OVMF
            full = os.path.join(base, name)
            rel = os.path.relpath(full, esp).replace("\\", "/")
            with open(full, "rb") as f:
                files.append((rel, f.read()))
    files.sort()
    if not files:
        raise SystemExit("ESP directory %s is empty" % esp)
    return files


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--esp", default=os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "build", "esp"))
    ap.add_argument("--output", default=os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "build", "zenox.iso"))
    ap.add_argument("--timestamp", type=int, default=None, help="Unix timestamp for reproducible builds")
    args = ap.parse_args()

    files = collect_esp(args.esp)
    if args.timestamp is not None:
        ts = args.timestamp
    elif os.environ.get("SOURCE_DATE_EPOCH"):
        ts = int(os.environ["SOURCE_DATE_EPOCH"])
    else:
        ts = int(max(os.path.getmtime(os.path.join(args.esp, rel)) for rel, _ in files))

    fat = build_fat_image(files, ts)
    iso = build_iso(files, fat, ts)

    os.makedirs(os.path.dirname(args.output), exist_ok=True)
    with open(args.output, "wb") as f:
        f.write(iso)
    print("ISO: %s (%d bytes, %d sectors)" % (args.output, len(iso), len(iso) // ISO_SECTOR))


if __name__ == "__main__":
    sys.exit(main())
