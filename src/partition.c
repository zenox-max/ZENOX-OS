#include "partition.h"
#include "memory.h"
#include "string.h"

/*
 * GPT and MBR parsing over the block layer. Every on-disk structure is
 * untrusted: signatures, CRCs, sizes, counts, ranges and overlaps are
 * validated before a partition is accepted. Parsing is independent of any
 * filesystem.
 */

#define GPT_SIGNATURE      "EFI PART"
#define GPT_REVISION_1_0   0x00010000u
#define GPT_HEADER_MIN     92u
#define GPT_MAX_ENTRIES    128u
#define GPT_MIN_ENTRY_SIZE 128u
#define GPT_MAX_ENTRY_SIZE 512u

typedef struct __attribute__((packed)) {
    uint8_t  signature[8];
    uint32_t revision;
    uint32_t header_size;
    uint32_t header_crc;
    uint32_t reserved;
    uint64_t my_lba;
    uint64_t alternate_lba;
    uint64_t first_usable;
    uint64_t last_usable;
    uint8_t  disk_guid[16];
    uint64_t entries_lba;
    uint32_t num_entries;
    uint32_t entry_size;
    uint32_t entries_crc;
} gpt_header_t;

typedef struct __attribute__((packed)) {
    uint8_t  type_guid[16];
    uint8_t  unique_guid[16];
    uint64_t first_lba;
    uint64_t last_lba;
    uint64_t attributes;
    uint16_t name[36];
} gpt_entry_raw_t;

typedef struct __attribute__((packed)) {
    uint8_t  status;
    uint8_t  chs_first[3];
    uint8_t  type;
    uint8_t  chs_last[3];
    uint32_t lba;
    uint32_t sectors;
} mbr_entry_raw_t;

typedef struct {
    uint32_t scheme;
    uint32_t count;
    uint64_t start;
    uint64_t count_sectors;
    uint8_t  type_guid[16];
    uint8_t  unique_guid[16];
    uint64_t attributes;
    bool     bootable;
    bool     extended;
    uint8_t  mbr_type;
} part_desc_t;

static uint32_t crc32(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= p[i];
        for (int b = 0; b < 8; b++) {
            if (crc & 1u) {
                crc = (crc >> 1) ^ 0xEDB88320u;
            } else {
                crc >>= 1;
            }
        }
    }
    return ~crc;
}

static uint64_t rd64(const uint8_t *p)
{
    uint64_t v;
    memcpy(&v, p, 8);
    return v;
}

const char *partition_error_name(int err)
{
    switch (err) {
    case PART_OK:            return "ok";
    case PART_ERR_IO:        return "device I/O error";
    case PART_ERR_SIGNATURE: return "bad signature";
    case PART_ERR_CRC:       return "checksum mismatch";
    case PART_ERR_RANGE:     return "entry outside device capacity";
    case PART_ERR_OVERLAP:   return "overlapping partitions";
    case PART_ERR_MALFORMED: return "malformed table";
    case PART_ERR_NO_TABLE:  return "no partition table";
    case PART_ERR_MEMORY:    return "out of memory";
    default:                return "unknown";
    }
}

/* ---------------------------------------------------------------- */
/* Bounded child devices                                            */
/* ---------------------------------------------------------------- */
static int view_read(block_device_t *dev, uint64_t lba, uint32_t count, void *buffer)
{
    partition_view_t *v = (partition_view_t *)dev->private_data;
    if (lba > v->count || count > v->count - lba) {
        return BLOCK_EINVAL; /* never touch adjacent partitions */
    }
    return block_read(v->parent, v->start + lba, count, buffer);
}

static int view_write(block_device_t *dev, uint64_t lba, uint32_t count, void *buffer)
{
    partition_view_t *v = (partition_view_t *)dev->private_data;
    if (lba > v->count || count > v->count - lba) {
        return BLOCK_EINVAL;
    }
    return block_write(v->parent, v->start + lba, count, buffer);
}

static int view_flush(block_device_t *dev)
{
    partition_view_t *v = (partition_view_t *)dev->private_data;
    return block_flush(v->parent);
}

static void part_bind(partition_t *part, block_device_t *parent, const part_desc_t *d,
                      uint32_t index)
{
    part->index = index;
    part->scheme = d->scheme;
    part->start_lba = d->start;
    part->sector_count = d->count_sectors;
    part->attributes = d->attributes;
    part->bootable = d->bootable;
    part->extended = d->extended;
    part->mbr_type = d->mbr_type;
    memcpy(part->type_guid, d->type_guid, 16);
    memcpy(part->unique_guid, d->unique_guid, 16);

    partition_view_init(part, parent, d->start, d->count_sectors);
}

void partition_view_init(partition_t *part, block_device_t *parent,
                         uint64_t start, uint64_t count)
{
    part->view.parent = parent;
    part->view.start = start;
    part->view.count = count;

    strncpy(part->dev.name, "view0", BLOCK_NAME_MAX - 1);
    part->dev.sector_size = parent->sector_size;
    part->dev.sector_count = count;
    part->dev.read_only = parent->read_only;
    part->dev.read = view_read;
    part->dev.write = view_write;
    part->dev.flush = view_flush;
    part->dev.supports_flush = parent->supports_flush;
    part->dev.private_data = &part->view;
}

/* ---------------------------------------------------------------- */
/* GPT                                                              */
/* ---------------------------------------------------------------- */
static int gpt_read_header(block_device_t *parent, uint64_t lba, gpt_header_t *out,
                           uint8_t **entries_out)
{
    const uint32_t ssize = parent->sector_size;
    uint8_t *sector = (uint8_t *)kmalloc(ssize);
    if (!sector) {
        return PART_ERR_MEMORY;
    }
    int rc = PART_OK;
    if (block_read(parent, lba, 1, sector) != BLOCK_OK) {
        rc = PART_ERR_IO;
        goto out;
    }
    memcpy(out, sector, sizeof(*out));
    if (memcmp(out->signature, GPT_SIGNATURE, 8) != 0) {
        rc = PART_ERR_SIGNATURE;
        goto out;
    }
    if (out->revision != GPT_REVISION_1_0) {
        rc = PART_ERR_MALFORMED;
        goto out;
    }
    if (out->header_size < GPT_HEADER_MIN || out->header_size > ssize) {
        rc = PART_ERR_MALFORMED;
        goto out;
    }
    uint32_t saved_crc = out->header_crc;
    memset(sector + 16, 0, 4); /* CRC field inside the buffer being summed */
    uint32_t computed = crc32(sector, out->header_size);
    memcpy(sector + 16, &saved_crc, 4);
    out->header_crc = saved_crc;
    if (computed != saved_crc) {
        rc = PART_ERR_CRC;
        goto out;
    }
    if (out->my_lba != lba || out->alternate_lba == lba || out->alternate_lba >= parent->sector_count) {
        rc = PART_ERR_MALFORMED;
        goto out;
    }
    if (out->first_usable > out->last_usable || out->last_usable >= parent->sector_count) {
        rc = PART_ERR_RANGE;
        goto out;
    }
    if (out->num_entries == 0 || out->num_entries > GPT_MAX_ENTRIES ||
        out->entry_size < GPT_MIN_ENTRY_SIZE || out->entry_size > GPT_MAX_ENTRY_SIZE ||
        (out->entry_size % 8u) != 0) {
        rc = PART_ERR_MALFORMED;
        goto out;
    }
    uint64_t entries_bytes;
    if (__builtin_mul_overflow((uint64_t)out->num_entries, (uint64_t)out->entry_size, &entries_bytes)) {
        rc = PART_ERR_MALFORMED;
        goto out;
    }
    uint64_t sectors = (entries_bytes + ssize - 1u) / ssize;
    if (out->entries_lba >= parent->sector_count ||
        sectors > parent->sector_count - out->entries_lba) {
        rc = PART_ERR_RANGE;
        goto out;
    }
    uint8_t *entries = (uint8_t *)kmalloc((size_t)sectors * ssize);
    if (!entries) {
        rc = PART_ERR_MEMORY;
        goto out;
    }
    if (block_read(parent, out->entries_lba, (uint32_t)sectors, entries) != BLOCK_OK) {
        kfree(entries);
        rc = PART_ERR_IO;
        goto out;
    }
    if (crc32(entries, (size_t)entries_bytes) != out->entries_crc) {
        kfree(entries);
        rc = PART_ERR_CRC;
        goto out;
    }
    *entries_out = entries;

out:
    kfree(sector);
    return rc;
}

static int gpt_collect(const gpt_header_t *hdr, const uint8_t *entries,
                       uint64_t capacity, part_desc_t *out, uint32_t max, uint32_t *count)
{
    uint32_t n = 0;
    for (uint32_t i = 0; i < hdr->num_entries; i++) {
        const uint8_t *e = entries + (uint64_t)i * hdr->entry_size;
        bool used = false;
        for (int k = 0; k < 16; k++) {
            if (e[k] != 0) {
                used = true;
                break;
            }
        }
        if (!used) {
            continue; /* unused entry */
        }
        if (n >= max) {
            return PART_ERR_MALFORMED;
        }
        part_desc_t *d = &out[n];
        memset(d, 0, sizeof(*d));
        d->scheme = PART_SCHEME_GPT;
        d->start = rd64(e + 32);
        uint64_t last = rd64(e + 40);
        d->attributes = rd64(e + 48);
        memcpy(d->type_guid, e, 16);
        memcpy(d->unique_guid, e + 16, 16);
        if (last < d->start || d->start < hdr->first_usable || last > hdr->last_usable ||
            last >= capacity) {
            return PART_ERR_RANGE;
        }
        d->count_sectors = last - d->start + 1;
        n++;
    }
    *count = n;
    return PART_OK;
}

static int gpt_scan(block_device_t *parent, partition_table_t *table, part_desc_t *desc,
                    uint32_t *desc_count)
{
    gpt_header_t primary;
    uint8_t *entries = NULL;
    int rc_primary = gpt_read_header(parent, 1, &primary, &entries);
    gpt_header_t backup;
    uint8_t *backup_entries = NULL;
    int rc_backup = gpt_read_header(parent, parent->sector_count - 1, &backup, &backup_entries);

    table->gpt_primary_ok = rc_primary == PART_OK;
    table->gpt_backup_ok = rc_backup == PART_OK;
    table->gpt_inconsistent = false;

    const gpt_header_t *use = NULL;
    const uint8_t *use_entries = NULL;
    int result;
    if (rc_primary == PART_OK) {
        use = &primary;
        use_entries = entries;
        if (rc_backup == PART_OK) {
            if (primary.entries_crc != backup.entries_crc ||
                primary.num_entries != backup.num_entries ||
                primary.entry_size != backup.entry_size ||
                primary.first_usable != backup.first_usable ||
                primary.last_usable != backup.last_usable) {
                table->gpt_inconsistent = true; /* documented: primary wins */
            }
        }
    } else if (rc_backup == PART_OK) {
        use = &backup;
        use_entries = backup_entries;
    } else {
        result = rc_primary;
        goto out;
    }

    result = gpt_collect(use, use_entries, parent->sector_count, desc, PART_MAX, desc_count);

out:
    if (entries) {
        kfree(entries);
    }
    if (backup_entries) {
        kfree(backup_entries);
    }
    return result;
}

/* ---------------------------------------------------------------- */
/* MBR                                                              */
/* ---------------------------------------------------------------- */
#define MBR_TYPE_EXTENDED 0x05
#define MBR_TYPE_EXT_LBA  0x0F
#define MBR_TYPE_LINUX_EXT 0x85
#define MBR_TYPE_PROTECTIVE 0xEE

static int mbr_scan(block_device_t *parent, part_desc_t *desc, uint32_t *desc_count,
                    bool *protective)
{
    uint8_t sector[4096];
    if (parent->sector_size > sizeof(sector) || parent->sector_size < 512 ||
        block_read(parent, 0, 1, sector) != BLOCK_OK) {
        return PART_ERR_IO;
    }
    if (sector[510] != 0x55 || sector[511] != 0xAA) {
        return PART_ERR_SIGNATURE;
    }
    *protective = false;
    uint32_t n = 0;
    for (uint32_t i = 0; i < 4; i++) {
        mbr_entry_raw_t e;
        memcpy(&e, sector + 446 + i * 16, sizeof(e));
        if (e.type == 0 && e.lba == 0 && e.sectors == 0) {
            continue; /* unused */
        }
        if (e.type == MBR_TYPE_PROTECTIVE) {
            *protective = true;
            continue;
        }
        if (e.lba == 0 || e.sectors == 0) {
            return PART_ERR_MALFORMED;
        }
        uint64_t end;
        if (__builtin_add_overflow((uint64_t)e.lba, (uint64_t)e.sectors, &end) ||
            end > parent->sector_count) {
            return PART_ERR_RANGE;
        }
        if (n >= PART_MAX) {
            return PART_ERR_MALFORMED;
        }
        part_desc_t *d = &desc[n];
        memset(d, 0, sizeof(*d));
        d->scheme = PART_SCHEME_MBR;
        d->start = e.lba;
        d->count_sectors = e.sectors;
        d->bootable = (e.status & 0x80u) != 0;
        d->mbr_type = e.type;
        d->extended = e.type == MBR_TYPE_EXTENDED || e.type == MBR_TYPE_EXT_LBA ||
                      e.type == MBR_TYPE_LINUX_EXT;
        n++;
    }
    *desc_count = n;
    return PART_OK;
}

/* ---------------------------------------------------------------- */
/* Public scan                                                      */
/* ---------------------------------------------------------------- */
static int check_overlap(const part_desc_t *desc, uint32_t count)
{
    for (uint32_t i = 0; i < count; i++) {
        for (uint32_t j = 0; j < i; j++) {
            uint64_t a0 = desc[i].start;
            uint64_t a1 = desc[i].start + desc[i].count_sectors;
            uint64_t b0 = desc[j].start;
            uint64_t b1 = desc[j].start + desc[j].count_sectors;
            if (a0 < b1 && b0 < a1) {
                return PART_ERR_OVERLAP;
            }
        }
    }
    return PART_OK;
}

int partition_scan(block_device_t *parent, partition_table_t *table)
{
    if (parent == NULL || table == NULL || parent->sector_count < 2) {
        return PART_ERR_NO_TABLE;
    }
    memset(table, 0, sizeof(*table));

    part_desc_t desc[PART_MAX];
    uint32_t desc_count = 0;
    uint8_t sector[4096];
    if (parent->sector_size > sizeof(sector) || parent->sector_size < 512 ||
        block_read(parent, 0, 1, sector) != BLOCK_OK) {
        return PART_ERR_IO;
    }
    bool signature_ok = sector[510] == 0x55 && sector[511] == 0xAA;
    bool protective = false;
    if (signature_ok) {
        for (uint32_t i = 0; i < 4; i++) {
            if (sector[446 + i * 16 + 4] == MBR_TYPE_PROTECTIVE) {
                protective = true;
            }
        }
    }

    int rc;
    if (protective) {
        rc = gpt_scan(parent, table, desc, &desc_count);
        table->scheme = PART_SCHEME_GPT;
        if (rc != PART_OK) {
            return rc; /* never interpret a protective MBR as real partitions */
        }
    } else {
        bool is_protective = false;
        rc = mbr_scan(parent, desc, &desc_count, &is_protective);
        table->scheme = PART_SCHEME_MBR;
        if (rc != PART_OK) {
            return rc;
        }
    }

    rc = check_overlap(desc, desc_count);
    if (rc != PART_OK) {
        return rc;
    }

    table->count = desc_count;
    for (uint32_t i = 0; i < desc_count; i++) {
        part_bind(&table->parts[i], parent, &desc[i], i);
    }
    return PART_OK;
}
