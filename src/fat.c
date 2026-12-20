#include "fat.h"
#include "vfs.h"
#include "memory.h"
#include "string.h"

/*
 * Read-only FAT12/16/32 driver.
 *
 * All on-disk metadata is untrusted: the BPB is range-checked and cross-checked
 * against the derived cluster count, cluster chains are bounded and checked
 * for cycles, directory traversal is capped, and long-file-name sequences are
 * validated (sequence order, last flag, checksum).
 */

#define FAT_ATTR_READ_ONLY 0x01
#define FAT_ATTR_HIDDEN    0x02
#define FAT_ATTR_SYSTEM    0x04
#define FAT_ATTR_VOLUME    0x08
#define FAT_ATTR_DIR       0x10
#define FAT_ATTR_ARCHIVE   0x20
#define FAT_ATTR_LFN       0x0F

#define FAT_MAX_DIR_CLUSTERS 512u
#define FAT_MAX_DIR_ENTRIES  8192u
#define FAT_MAX_LFN_ENTRIES  20u

typedef struct {
    block_device_t *dev;
    uint32_t bytes_per_sector;
    uint32_t sectors_per_cluster;
    uint32_t cluster_bytes;
    uint32_t reserved;
    uint32_t num_fats;
    uint32_t root_entries;
    uint64_t total_sectors;
    uint32_t fat_size;
    uint32_t root_dir_sectors;
    uint64_t data_offset;
    uint32_t cluster_count;
    uint32_t root_cluster;
    uint32_t type; /* 12, 16 or 32 */

    uint32_t cache_sector;
    bool     cache_valid;
    uint8_t  cache[4096];

    uint32_t alloc_hint;
    uint32_t free_clusters;
    bool     fsinfo_valid;
    uint32_t fsinfo_sector;
} fat_fs_t;

typedef struct {
    uint32_t first_cluster; /* 0 = fixed root directory (FAT12/16) */
    uint64_t size;
    uint8_t  attr;
    uint64_t dirent_sector;  /* location of the 32-byte entry (0 = root) */
    uint32_t dirent_offset;
    uint64_t dirent_index;   /* logical entry index inside the directory */
    uint32_t parent_cluster; /* directory that contains the entry */
    uint8_t  lfn_count;      /* long-name entries preceding the entry */
    bool     has_lfn;
} fat_node_t;

static uint8_t g_sector[4096];

static uint32_t rd16(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* ---------------------------------------------------------------- */
/* Raw sector and FAT access                                        */
/* ---------------------------------------------------------------- */
static int read_sector(fat_fs_t *fs, uint64_t sector, uint8_t *buf)
{
    if (sector >= fs->dev->sector_count) {
        return VFS_EIO;
    }
    return block_read(fs->dev, sector, 1, buf) == BLOCK_OK ? VFS_OK : VFS_EIO;
}

static int fat_read_byte(fat_fs_t *fs, uint64_t byte_index, uint8_t *out)
{
    uint64_t sector = (uint64_t)fs->reserved + byte_index / fs->bytes_per_sector;
    uint32_t off = (uint32_t)(byte_index % fs->bytes_per_sector);
    if (sector < fs->reserved || sector >= (uint64_t)fs->reserved + fs->fat_size) {
        return VFS_EIO;
    }
    if (!fs->cache_valid || fs->cache_sector != (uint32_t)sector) {
        if (read_sector(fs, sector, fs->cache) != VFS_OK) {
            return VFS_EIO;
        }
        fs->cache_sector = (uint32_t)sector;
        fs->cache_valid = true;
    }
    *out = fs->cache[off];
    return VFS_OK;
}

static int fat_entry(fat_fs_t *fs, uint32_t cluster, uint32_t *value)
{
    uint64_t byte_index;
    uint32_t bytes;
    if (fs->type == 32) {
        byte_index = (uint64_t)cluster * 4u;
        bytes = 4;
    } else if (fs->type == 16) {
        byte_index = (uint64_t)cluster * 2u;
        bytes = 2;
    } else {
        byte_index = (uint64_t)cluster + cluster / 2u;
        bytes = 2;
    }
    uint32_t v = 0;
    for (uint32_t i = 0; i < bytes; i++) {
        uint8_t b;
        if (fat_read_byte(fs, byte_index + i, &b) != VFS_OK) {
            return VFS_EIO;
        }
        v |= (uint32_t)b << (8u * i);
    }
    if (fs->type == 12) {
        v = (cluster & 1u) ? (v >> 4) : (v & 0xFFFu);
    } else if (fs->type == 32) {
        v &= 0x0FFFFFFFu;
    }
    *value = v;
    return VFS_OK;
}

static bool fat_is_eoc(fat_fs_t *fs, uint32_t v)
{
    return (fs->type == 12 && v >= 0xFF8u) ||
           (fs->type == 16 && v >= 0xFFF8u) ||
           (fs->type == 32 && v >= 0x0FFFFFF8u);
}

/* Next cluster in a chain, or VFS_EIO on an invalid entry. *next = 0 at EOC. */
static int fat_next(fat_fs_t *fs, uint32_t cluster, uint32_t *next)
{
    uint32_t v;
    if (fat_entry(fs, cluster, &v) != VFS_OK) {
        return VFS_EIO;
    }
    if (fat_is_eoc(fs, v)) {
        *next = 0;
        return VFS_OK;
    }
    if (v < 2 || v >= fs->cluster_count + 2u) {
        return VFS_EIO; /* free, reserved, bad or out of range */
    }
    *next = v;
    return VFS_OK;
}

/* Floyd cycle detection plus a length bound. */
static int fat_chain_check(fat_fs_t *fs, uint32_t start, uint32_t max_clusters)
{
    if (start < 2 || start >= fs->cluster_count + 2u) {
        return VFS_EIO;
    }
    uint32_t slow = start;
    uint32_t fast = start;
    uint32_t steps = 0;
    for (;;) {
        if (fat_next(fs, slow, &slow) != VFS_OK) {
            return VFS_EIO;
        }
        if (slow == 0) {
            return VFS_OK; /* reached EOC */
        }
        if (fat_next(fs, fast, &fast) != VFS_OK) {
            return VFS_EIO;
        }
        if (fast == 0) {
            return VFS_OK;
        }
        if (fat_next(fs, fast, &fast) != VFS_OK) {
            return VFS_EIO;
        }
        if (fast == 0) {
            return VFS_OK;
        }
        if (slow == fast) {
            return VFS_EIO; /* cycle */
        }
        if (++steps > max_clusters) {
            return VFS_EIO; /* too long */
        }
    }
}

static int cluster_to_sector(fat_fs_t *fs, uint32_t cluster, uint64_t *sector)
{
    if (cluster < 2 || cluster >= fs->cluster_count + 2u) {
        return VFS_EIO;
    }
    *sector = fs->data_offset + (uint64_t)(cluster - 2u) * fs->sectors_per_cluster;
    return VFS_OK;
}

/* ---------------------------------------------------------------- */
/* Directory iteration                                              */
/* ---------------------------------------------------------------- */
typedef struct {
    char     name[VFS_NAME_MAX];
    uint8_t  attr;
    uint32_t cluster;
    uint64_t size;
    uint64_t sector;
    uint32_t offset;
    uint64_t index;          /* logical entry index inside the directory */
    uint8_t  lfn_count;
    uint8_t  short_name[11];
    bool     has_lfn;
} fat_dirent_t;

typedef int (*fat_iter_cb)(void *ctx, const fat_dirent_t *ent);

static void format_short_name(const uint8_t *e, char *out, size_t out_len)
{
    char base[9];
    char ext[4];
    uint32_t n = 0;
    for (uint32_t i = 0; i < 8 && e[i] != ' '; i++) {
        base[n++] = (char)(i == 0 && e[0] == 0x05 ? 0xE5 : e[i]);
    }
    base[n] = '\0';
    n = 0;
    for (uint32_t i = 8; i < 11 && e[i] != ' '; i++) {
        ext[n++] = (char)e[i];
    }
    ext[n] = '\0';

    /* NT case flags: bit 3 = lowercase base, bit 4 = lowercase extension. */
    uint8_t flags = e[12];
    if (flags & 0x08) {
        for (char *p = base; *p; p++) {
            if (*p >= 'A' && *p <= 'Z') {
                *p = (char)(*p - 'A' + 'a');
            }
        }
    }
    if (flags & 0x10) {
        for (char *p = ext; *p; p++) {
            if (*p >= 'A' && *p <= 'Z') {
                *p = (char)(*p - 'A' + 'a');
            }
        }
    }

    size_t pos = 0;
    for (const char *p = base; *p && pos + 1 < out_len; p++) {
        out[pos++] = *p;
    }
    if (ext[0]) {
        if (pos + 1 < out_len) {
            out[pos++] = '.';
        }
        for (const char *p = ext; *p && pos + 1 < out_len; p++) {
            out[pos++] = *p;
        }
    }
    out[pos] = '\0';
}

static uint8_t lfn_checksum(const uint8_t *short_name)
{
    uint8_t sum = 0;
    for (int i = 0; i < 11; i++) {
        sum = (uint8_t)(((sum & 1u) << 7) + (sum >> 1) + short_name[i]);
    }
    return sum;
}

typedef struct {
    uint16_t chars[260];
    uint32_t count;      /* LFN entries seen */
    uint32_t expected;   /* sequence count from the last entry */
    bool     valid;
    bool     last_seen;
    uint8_t  checksum;
} lfn_state_t;

static void lfn_reset(lfn_state_t *l)
{
    memset(l, 0, sizeof(*l));
    l->valid = true;
}

/* Process one LFN entry; returns false on a malformed sequence. */
static bool lfn_entry(lfn_state_t *l, const uint8_t *e)
{
    const uint32_t seq_raw = e[0];
    if (seq_raw == 0xE5) {
        return false;
    }
    const uint32_t seq = seq_raw & 0x1F;
    if (seq == 0 || seq > FAT_MAX_LFN_ENTRIES) {
        return false;
    }
    if (seq_raw & 0x40) {
        if (l->count != 0) {
            return false; /* new sequence without completing the old one */
        }
        l->expected = seq;
        l->last_seen = true;
        l->checksum = e[13];
    }
    if (!l->last_seen || seq > l->expected || l->count + 1 != seq) {
        /* entries arrive in reverse order: expected, expected-1, ... */
        if (seq != l->expected - l->count) {
            return false;
        }
    }
    const uint32_t base = (seq - 1u) * 13u;
    static const uint8_t offsets[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
    for (uint32_t i = 0; i < 13; i++) {
        uint16_t ch = (uint16_t)(e[offsets[i]] | (e[offsets[i] + 1] << 8));
        if (base + i < 260) {
            l->chars[base + i] = ch;
        }
    }
    l->count++;
    return true;
}

static int lfn_commit(lfn_state_t *l, const uint8_t *short_entry, char *out, size_t out_len)
{
    if (l->count == 0) {
        return 0;
    }
    if (l->count != l->expected || l->checksum != lfn_checksum(short_entry)) {
        return -1;
    }
    size_t pos = 0;
    for (uint32_t i = 0; i < l->expected * 13u; i++) {
        uint16_t ch = l->chars[i];
        if (ch == 0) {
            break;
        }
        if (pos + 1 >= out_len) {
            return -1; /* too long for the VFS */
        }
        out[pos++] = ch < 0x80 ? (char)ch : '?';
    }
    out[pos] = '\0';
    return 1;
}

/*
 * Iterate a directory. dir_cluster == 0 means the fixed root directory
 * (FAT12/16). The callback returns nonzero to stop early.
 */
static int fat_iterate(fat_fs_t *fs, uint32_t dir_cluster, fat_iter_cb cb, void *ctx)
{
    uint32_t entries = 0;
    lfn_state_t lfn;
    lfn_reset(&lfn);

    uint32_t cluster = dir_cluster;
    uint32_t steps = 0;
    bool fixed_root = dir_cluster == 0 && fs->type != 32;
    uint64_t logical = 0; /* 32-byte entry index across the whole directory */

    uint32_t root_sector = 0;
    uint32_t root_sectors = fs->root_dir_sectors;

    for (;;) {
        uint64_t sector = 0;
        uint32_t sectors = 0;
        if (fixed_root) {
            sector = fs->reserved + (uint64_t)fs->num_fats * fs->fat_size + root_sector;
            sectors = 1;
            if (root_sector >= root_sectors) {
                break;
            }
            root_sector++;
        } else {
            if (cluster < 2 || cluster >= fs->cluster_count + 2u) {
                return VFS_EIO;
            }
            if (cluster_to_sector(fs, cluster, &sector) != VFS_OK) {
                return VFS_EIO;
            }
            sectors = fs->sectors_per_cluster;
        }

        for (uint32_t s = 0; s < sectors; s++) {
            if (read_sector(fs, sector + s, g_sector) != VFS_OK) {
                return VFS_EIO;
            }
            for (uint32_t off = 0; off + 32 <= fs->bytes_per_sector; off += 32) {
                const uint8_t *e = g_sector + off;
                const uint64_t entry_index = logical++;
                if (e[0] == 0x00) {
                    return VFS_OK; /* end of directory */
                }
                if (++entries > FAT_MAX_DIR_ENTRIES) {
                    return VFS_EIO;
                }
                if (e[0] == 0xE5) {
                    lfn_reset(&lfn);
                    continue;
                }
                const uint8_t attr = e[11];
                if (attr == FAT_ATTR_LFN) {
                    if (!lfn.valid || !lfn_entry(&lfn, e)) {
                        return VFS_EIO;
                    }
                    continue;
                }
                if (attr & FAT_ATTR_VOLUME) {
                    lfn_reset(&lfn);
                    continue;
                }

                fat_dirent_t ent;
                memset(&ent, 0, sizeof(ent));
                char long_name[VFS_NAME_MAX];
                int lfn_rc = lfn_commit(&lfn, e, long_name, sizeof(long_name));
                if (lfn_rc < 0) {
                    return VFS_EIO;
                }
                if (lfn_rc > 0) {
                    strncpy(ent.name, long_name, VFS_NAME_MAX - 1);
                } else {
                    format_short_name(e, ent.name, sizeof(ent.name));
                }
                ent.has_lfn = lfn_rc > 0;
                ent.lfn_count = lfn_rc > 0 ? (uint8_t)lfn.count : 0;
                ent.index = entry_index;
                memcpy(ent.short_name, e, 11);
                lfn_reset(&lfn);

                if (strcmp(ent.name, ".") == 0 || strcmp(ent.name, "..") == 0) {
                    continue;
                }
                ent.attr = attr;
                ent.cluster = rd16(e + 26);
                if (fs->type == 32) {
                    ent.cluster |= (uint32_t)rd16(e + 20) << 16;
                }
                ent.size = rd32(e + 28);
                ent.sector = sector + s;
                ent.offset = off;
                int cb_rc = cb(ctx, &ent);
                if (cb_rc != 0) {
                    return cb_rc > 0 ? VFS_OK : cb_rc;
                }
            }
        }

        if (fixed_root) {
            continue;
        }
        uint32_t next;
        if (fat_next(fs, cluster, &next) != VFS_OK) {
            return VFS_EIO;
        }
        if (next == 0) {
            return VFS_OK;
        }
        if (++steps > FAT_MAX_DIR_CLUSTERS) {
            return VFS_EIO;
        }
        cluster = next;
    }
    return VFS_OK;
}

/* ---------------------------------------------------------------- */
/* Inodes                                                           */
/* ---------------------------------------------------------------- */
typedef struct {
    uint32_t cluster;
    bool     is_dir;
    uint64_t size;
    uint8_t  attr;
    uint64_t sector;
    uint32_t offset;
    uint64_t index;
    uint8_t  lfn_count;
    bool     has_lfn;
    uint32_t parent_cluster;
} fat_entry_info_t;

static vfs_inode_t *make_inode(fat_fs_t *fs, vfs_superblock_t *sb, const fat_entry_info_t *info)
{
    vfs_inode_t *inode = (vfs_inode_t *)kzalloc(sizeof(vfs_inode_t));
    fat_node_t *node = (fat_node_t *)kzalloc(sizeof(fat_node_t));
    if (!inode || !node) {
        kfree(inode);
        kfree(node);
        return NULL;
    }
    node->first_cluster = info->cluster;
    node->size = info->size;
    node->attr = info->attr;
    node->dirent_sector = info->sector;
    node->dirent_offset = info->offset;
    node->dirent_index = info->index;
    node->lfn_count = info->lfn_count;
    node->has_lfn = info->has_lfn;
    node->parent_cluster = info->parent_cluster;
    inode->ino = info->cluster;
    inode->mode = info->is_dir ? VFS_MODE_DIR : VFS_MODE_FILE;
    inode->size = info->size;
    inode->links = 1;
    inode->fs_data = node;
    inode->sb = sb;
    (void)fs;
    return inode;
}

typedef struct {
    const char *name;
    uint32_t cluster;
    bool     is_dir;
    uint64_t size;
    uint8_t  attr;
    uint64_t sector;
    uint32_t offset;
    uint64_t index;
    uint8_t  lfn_count;
    bool     has_lfn;
    bool     found;
} lookup_ctx_t;

static int lookup_cb(void *ctx, const fat_dirent_t *ent)
{
    lookup_ctx_t *l = (lookup_ctx_t *)ctx;
    if (strcasecmp(ent->name, l->name) != 0) {
        return 0;
    }
    l->cluster = ent->cluster;
    l->is_dir = (ent->attr & FAT_ATTR_DIR) != 0;
    l->size = ent->size;
    l->attr = ent->attr;
    l->sector = ent->sector;
    l->offset = ent->offset;
    l->index = ent->index;
    l->lfn_count = ent->lfn_count;
    l->has_lfn = ent->has_lfn;
    l->found = true;
    return 1; /* stop */
}

static int fat_lookup(vfs_superblock_t *sb, vfs_inode_t *dir, const char *name,
                      vfs_inode_t **out)
{
    fat_fs_t *fs = (fat_fs_t *)sb->fs_data;
    fat_node_t *dn = (fat_node_t *)dir->fs_data;
    if (dn == NULL || (dir->mode & VFS_MODE_DIR) == 0) {
        return VFS_ENOTDIR;
    }

    lookup_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.name = name;
    int rc = fat_iterate(fs, dn->first_cluster, lookup_cb, &ctx);
    if (rc != VFS_OK) {
        return rc;
    }
    if (!ctx.found) {
        return VFS_ENOENT;
    }
    fat_entry_info_t info;
    memset(&info, 0, sizeof(info));
    info.cluster = ctx.cluster;
    info.is_dir = ctx.is_dir;
    info.size = ctx.size;
    info.attr = ctx.attr;
    info.sector = ctx.sector;
    info.offset = ctx.offset;
    info.index = ctx.index;
    info.lfn_count = ctx.lfn_count;
    info.has_lfn = ctx.has_lfn;
    info.parent_cluster = dn->first_cluster;
    vfs_inode_t *inode = make_inode(fs, sb, &info);
    if (inode == NULL) {
        return VFS_ENOMEM;
    }
    *out = inode;
    return VFS_OK;
}

typedef struct {
    uint32_t index;
    uint32_t seen;
    char    *name;
    size_t   name_len;
    uint32_t *mode;
    uint64_t *ino;
    bool     found;
} readdir_ctx_t;

static int readdir_cb(void *ctx, const fat_dirent_t *ent)
{
    readdir_ctx_t *r = (readdir_ctx_t *)ctx;
    if (r->seen++ != r->index) {
        return 0;
    }
    strncpy(r->name, ent->name, r->name_len - 1);
    *r->mode = (ent->attr & FAT_ATTR_DIR) ? VFS_MODE_DIR : VFS_MODE_FILE;
    *r->ino = ent->cluster;
    r->found = true;
    return 2; /* stop, success */
}

static int fat_readdir(vfs_superblock_t *sb, vfs_inode_t *dir, uint32_t index,
                       char *name, size_t name_len, uint32_t *mode, uint64_t *ino)
{
    fat_fs_t *fs = (fat_fs_t *)sb->fs_data;
    fat_node_t *dn = (fat_node_t *)dir->fs_data;
    if (dn == NULL || (dir->mode & VFS_MODE_DIR) == 0) {
        return VFS_ENOTDIR;
    }
    if (name == NULL || name_len == 0) {
        return VFS_EINVAL;
    }
    readdir_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.index = index;
    ctx.name = name;
    ctx.name_len = name_len;
    ctx.mode = mode;
    ctx.ino = ino;
    int rc = fat_iterate(fs, dn->first_cluster, readdir_cb, &ctx);
    if (rc != VFS_OK) {
        return rc;
    }
    return ctx.found ? VFS_OK : VFS_ENOENT;
}

static int fat_read(vfs_superblock_t *sb, vfs_inode_t *inode, uint64_t pos,
                    void *buf, size_t len, size_t *done)
{
    fat_fs_t *fs = (fat_fs_t *)sb->fs_data;
    fat_node_t *n = (fat_node_t *)inode->fs_data;
    *done = 0;
    if (n == NULL || (inode->mode & VFS_MODE_DIR)) {
        return VFS_EINVAL;
    }
    if (pos >= n->size) {
        return VFS_OK;
    }
    uint64_t remaining = n->size - pos;
    if (len > remaining) {
        len = remaining;
    }
    if (len == 0) {
        return VFS_OK;
    }
    if (n->first_cluster < 2) {
        return VFS_EIO;
    }

    /* Bound and validate the chain before reading. */
    uint64_t needed = (n->size + fs->cluster_bytes - 1u) / fs->cluster_bytes;
    if (fat_chain_check(fs, n->first_cluster, (uint32_t)(needed + 64u)) != VFS_OK) {
        return VFS_EIO;
    }

    uint32_t cluster = n->first_cluster;
    uint64_t skip = pos / fs->cluster_bytes;
    for (uint64_t i = 0; i < skip; i++) {
        uint32_t next;
        if (fat_next(fs, cluster, &next) != VFS_OK || next == 0) {
            return VFS_EIO;
        }
        cluster = next;
    }

    uint64_t in_cluster = pos % fs->cluster_bytes;
    uint8_t *out = (uint8_t *)buf;
    while (len > 0) {
        uint64_t base_sector;
        if (cluster_to_sector(fs, cluster, &base_sector) != VFS_OK) {
            return VFS_EIO;
        }
        uint64_t sector_index = in_cluster / fs->bytes_per_sector;
        uint32_t sector_off = (uint32_t)(in_cluster % fs->bytes_per_sector);
        if (sector_index >= fs->sectors_per_cluster) {
            uint32_t next;
            if (fat_next(fs, cluster, &next) != VFS_OK || next == 0) {
                return VFS_EIO;
            }
            cluster = next;
            in_cluster = 0;
            continue;
        }
        if (read_sector(fs, base_sector + sector_index, g_sector) != VFS_OK) {
            return VFS_EIO;
        }
        size_t chunk = fs->bytes_per_sector - sector_off;
        if (chunk > len) {
            chunk = len;
        }
        memcpy(out, g_sector + sector_off, chunk);
        out += chunk;
        len -= chunk;
        *done += chunk;
        in_cluster += chunk;
    }
    return VFS_OK;
}

static void fat_put_inode(vfs_superblock_t *sb, vfs_inode_t *inode)
{
    (void)sb;
    if (inode == NULL) {
        return;
    }
    kfree(inode->fs_data);
    kfree(inode);
}

static void fat_unmount(vfs_superblock_t *sb)
{
    kfree(sb->fs_data);
    sb->fs_data = NULL;
}

static int fat_mount(vfs_superblock_t *sb, block_device_t *dev)
{
    if (dev == NULL || dev->sector_size < 512 || dev->sector_size > sizeof(g_sector)) {
        return VFS_EINVAL;
    }
    if (block_read(dev, 0, 1, g_sector) != BLOCK_OK) {
        return VFS_EIO;
    }

    fat_fs_t *fs = (fat_fs_t *)kzalloc(sizeof(fat_fs_t));
    if (fs == NULL) {
        return VFS_ENOMEM;
    }
    fs->dev = dev;
    fs->alloc_hint = 2;
    fs->free_clusters = 0;
    fs->fsinfo_valid = false;
    fs->bytes_per_sector = rd16(g_sector + 11);
    fs->sectors_per_cluster = g_sector[13];
    fs->reserved = rd16(g_sector + 14);
    fs->num_fats = g_sector[16];
    fs->root_entries = rd16(g_sector + 17);
    const uint32_t total16 = rd16(g_sector + 19);
    const uint32_t fat16 = rd16(g_sector + 22);
    const uint32_t total32 = rd32(g_sector + 32);
    const uint32_t fat32 = rd32(g_sector + 36);
    fs->root_cluster = rd32(g_sector + 44);

    int rc = VFS_EIO;
    const uint32_t bps = fs->bytes_per_sector;
    if (bps != dev->sector_size || bps < 512 || bps > sizeof(g_sector) ||
        (bps & (bps - 1u)) != 0) {
        goto bad;
    }
    if (fs->sectors_per_cluster == 0 || (fs->sectors_per_cluster & (fs->sectors_per_cluster - 1u)) != 0 ||
        fs->sectors_per_cluster > 128) {
        goto bad;
    }
    fs->cluster_bytes = bps * fs->sectors_per_cluster;
    if (fs->cluster_bytes > 65536u) {
        goto bad;
    }
    if (fs->reserved < 1 || fs->num_fats < 1 || fs->num_fats > 4) {
        goto bad;
    }
    fs->total_sectors = total16 ? total16 : total32;
    fs->fat_size = fat16 ? fat16 : fat32;
    if (fs->total_sectors == 0 || fs->total_sectors > dev->sector_count || fs->fat_size == 0) {
        goto bad;
    }
    fs->root_dir_sectors = ((uint32_t)fs->root_entries * 32u + bps - 1u) / bps;
    uint64_t data_offset = (uint64_t)fs->reserved + (uint64_t)fs->num_fats * fs->fat_size +
                           fs->root_dir_sectors;
    if (data_offset >= fs->total_sectors) {
        goto bad;
    }
    fs->data_offset = data_offset;
    uint64_t data_sectors = fs->total_sectors - data_offset;
    uint64_t clusters = data_sectors / fs->sectors_per_cluster;
    if (clusters == 0 || clusters > 0x0FFFFFF5u) {
        goto bad;
    }
    fs->cluster_count = (uint32_t)clusters;

    const bool claims32 = fat16 == 0 && fs->root_entries == 0;
    if (claims32) {
        if (fat32 == 0 || clusters < 65525u || fs->root_cluster < 2 ||
            fs->root_cluster >= fs->cluster_count + 2u) {
            goto bad;
        }
        fs->type = 32;
    } else {
        if (clusters >= 65525u) {
            goto bad;
        }
        fs->type = clusters < 4085u ? 12u : 16u;
    }

    /* The FAT must be able to describe every cluster. */
    {
        uint64_t bits = fs->type == 12 ? 12u : (fs->type == 16 ? 16u : 32u);
        uint64_t needed = ((uint64_t)fs->cluster_count + 2u) * bits / 8u;
        if (needed > (uint64_t)fs->fat_size * bps) {
            goto bad;
        }
    }

    if (fs->type == 32) {
        fs->fsinfo_sector = rd16(g_sector + 48);
        if (fs->fsinfo_sector == 0 || fs->fsinfo_sector >= fs->reserved) {
            fs->fsinfo_sector = 1;
        }
        if (block_read(dev, fs->fsinfo_sector, 1, g_sector) == BLOCK_OK &&
            rd32(g_sector) == 0x41615252u && rd32(g_sector + 484) == 0x61417272u &&
            rd32(g_sector + 508) == 0xAA550000u) {
            fs->fsinfo_valid = true;
            fs->free_clusters = rd32(g_sector + 488);
            uint32_t next = rd32(g_sector + 492);
            if (next >= 2 && next < fs->cluster_count + 2u) {
                fs->alloc_hint = next;
            }
        }
    }

    sb->fs_data = fs;
    fat_entry_info_t root_info;
    memset(&root_info, 0, sizeof(root_info));
    root_info.cluster = fs->type == 32 ? fs->root_cluster : 0;
    root_info.is_dir = true;
    root_info.attr = FAT_ATTR_DIR;
    sb->root = make_inode(fs, sb, &root_info);
    if (sb->root == NULL) {
        kfree(fs);
        sb->fs_data = NULL;
        return VFS_ENOMEM;
    }
    return VFS_OK;

bad:
    kfree(fs);
    return rc;
}

/* ================================================================ */
/* Write support (M5 stage 3)                                       */
/* ================================================================ */
static uint32_t eoc_value(fat_fs_t *fs)
{
    return fs->type == 12 ? 0xFFFu : (fs->type == 16 ? 0xFFFFu : 0x0FFFFFFFu);
}

static int fat_write_bytes(fat_fs_t *fs, uint64_t byte_index, const uint8_t *bytes, uint32_t len)
{
    for (uint32_t copy = 0; copy < fs->num_fats; copy++) {
        uint32_t done = 0;
        while (done < len) {
            uint64_t bi = byte_index + done;
            uint64_t sector = (uint64_t)fs->reserved + (uint64_t)copy * fs->fat_size +
                              bi / fs->bytes_per_sector;
            uint32_t off = (uint32_t)(bi % fs->bytes_per_sector);
            uint32_t chunk = fs->bytes_per_sector - off;
            if (chunk > len - done) {
                chunk = len - done;
            }
            if (block_read(fs->dev, sector, 1, g_sector) != BLOCK_OK) {
                return VFS_EIO;
            }
            memcpy(g_sector + off, bytes + done, chunk);
            if (block_write(fs->dev, sector, 1, g_sector) != BLOCK_OK) {
                return VFS_EIO;
            }
            done += chunk;
        }
    }
    fs->cache_valid = false;
    return VFS_OK;
}

static int fat_set(fat_fs_t *fs, uint32_t cluster, uint32_t value)
{
    if (cluster < 2 || cluster >= fs->cluster_count + 2u) {
        return VFS_EIO;
    }
    if (fs->type == 12) {
        uint64_t idx = (uint64_t)cluster + cluster / 2u;
        uint8_t b0, b1;
        if (fat_read_byte(fs, idx, &b0) != VFS_OK || fat_read_byte(fs, idx + 1, &b1) != VFS_OK) {
            return VFS_EIO;
        }
        uint16_t word = (uint16_t)(b0 | (b1 << 8));
        if (cluster & 1u) {
            word = (uint16_t)((word & 0x000Fu) | ((value & 0xFFFu) << 4));
        } else {
            word = (uint16_t)((word & 0xF000u) | (value & 0xFFFu));
        }
        uint8_t out[2] = { (uint8_t)(word & 0xFF), (uint8_t)(word >> 8) };
        return fat_write_bytes(fs, idx, out, 2);
    }
    if (fs->type == 16) {
        uint8_t out[2] = { (uint8_t)(value & 0xFF), (uint8_t)((value >> 8) & 0xFF) };
        return fat_write_bytes(fs, (uint64_t)cluster * 2u, out, 2);
    }
    uint8_t out[4] = { (uint8_t)(value & 0xFF), (uint8_t)((value >> 8) & 0xFF),
                      (uint8_t)((value >> 16) & 0xFF), (uint8_t)((value >> 24) & 0xFF) };
    return fat_write_bytes(fs, (uint64_t)cluster * 4u, out, 4);
}

static int fat_fsinfo_update(fat_fs_t *fs)
{
    if (fs->type != 32 || !fs->fsinfo_valid) {
        return VFS_OK;
    }
    if (block_read(fs->dev, fs->fsinfo_sector, 1, g_sector) != BLOCK_OK) {
        return VFS_EIO;
    }
    uint32_t free_count = fs->free_clusters;
    memcpy(g_sector + 488, &free_count, 4);
    uint32_t next = fs->alloc_hint;
    memcpy(g_sector + 492, &next, 4);
    return block_write(fs->dev, fs->fsinfo_sector, 1, g_sector) == BLOCK_OK ? VFS_OK : VFS_EIO;
}

static int fat_alloc_cluster(fat_fs_t *fs, uint32_t *out)
{
    for (uint32_t c = fs->alloc_hint < 2 ? 2 : fs->alloc_hint; c < fs->cluster_count + 2u; c++) {
        uint32_t v;
        if (fat_entry(fs, c, &v) != VFS_OK) {
            return VFS_EIO;
        }
        if (v != 0) {
            continue;
        }
        if (fat_set(fs, c, eoc_value(fs)) != VFS_OK) {
            return VFS_EIO;
        }
        fs->alloc_hint = c + 1;
        if (fs->free_clusters > 0) {
            fs->free_clusters--;
        }
        (void)fat_fsinfo_update(fs);
        *out = c;
        return VFS_OK;
    }
    return VFS_ENOSPC;
}

static int fat_free_chain(fat_fs_t *fs, uint32_t start)
{
    uint32_t cluster = start;
    uint32_t steps = 0;
    while (cluster >= 2 && cluster < fs->cluster_count + 2u && steps <= fs->cluster_count) {
        uint32_t next;
        if (fat_next(fs, cluster, &next) != VFS_OK) {
            return VFS_EIO;
        }
        if (fat_set(fs, cluster, 0) != VFS_OK) {
            return VFS_EIO;
        }
        if (fs->free_clusters < fs->cluster_count) {
            fs->free_clusters++;
        }
        if (next == 0) {
            break;
        }
        cluster = next;
        steps++;
    }
    if (start < fs->alloc_hint) {
        fs->alloc_hint = start;
    }
    (void)fat_fsinfo_update(fs);
    return VFS_OK;
}

/* Write-back barrier. BLOCK_ENOTSUP means the backend cannot flush: the
 * operation still succeeds with the weaker durability guarantee documented in
 * docs/fat-filesystem.md. A real error fails the operation. */
static int fat_sync(fat_fs_t *fs)
{
    int rc = block_flush(fs->dev);
    if (rc == BLOCK_OK || rc == BLOCK_ENOTSUP) {
        return VFS_OK;
    }
    return VFS_EIO;
}

static int fat_update_dirent(fat_fs_t *fs, fat_node_t *n)
{
    if (n->dirent_sector == 0 && n->dirent_offset == 0) {
        return VFS_OK; /* root directory has no entry */
    }
    if (block_read(fs->dev, n->dirent_sector, 1, g_sector) != BLOCK_OK) {
        return VFS_EIO;
    }
    uint8_t *e = g_sector + n->dirent_offset;
    uint16_t lo = (uint16_t)(n->first_cluster & 0xFFFFu);
    memcpy(e + 26, &lo, 2);
    if (fs->type == 32) {
        uint16_t hi = (uint16_t)((n->first_cluster >> 16) & 0xFFFFu);
        memcpy(e + 20, &hi, 2);
    }
    uint32_t size32 = (uint32_t)n->size;
    memcpy(e + 28, &size32, 4);
    return block_write(fs->dev, n->dirent_sector, 1, g_sector) == BLOCK_OK ? VFS_OK : VFS_EIO;
}

static int fat_write(vfs_superblock_t *sb, vfs_inode_t *inode, uint64_t pos,
                     const void *buf, size_t len, size_t *done)
{
    fat_fs_t *fs = (fat_fs_t *)sb->fs_data;
    fat_node_t *n = (fat_node_t *)inode->fs_data;
    *done = 0;
    if (n == NULL || (inode->mode & VFS_MODE_DIR)) {
        return VFS_EINVAL;
    }
    if (pos > n->size) {
        return VFS_EINVAL; /* no sparse writes */
    }
    if (len == 0) {
        return VFS_OK;
    }

    const uint64_t end = pos + len;
    const uint64_t needed = (end + fs->cluster_bytes - 1u) / fs->cluster_bytes;

    uint32_t tail = 0;
    uint32_t have = 0;
    uint32_t cluster = n->first_cluster;
    while (cluster >= 2 && have <= fs->cluster_count) {
        tail = cluster;
        have++;
        uint32_t next;
        if (fat_next(fs, cluster, &next) != VFS_OK) {
            return VFS_EIO;
        }
        if (next == 0) {
            break;
        }
        cluster = next;
    }
    if (n->first_cluster == 0) {
        have = 0;
    }

    const uint32_t old_tail = tail;
    uint32_t first_new = 0;
    while (have < needed) {
        uint32_t c;
        int rc = fat_alloc_cluster(fs, &c);
        if (rc != VFS_OK) {
            if (first_new) {
                if (old_tail) {
                    (void)fat_set(fs, old_tail, eoc_value(fs));
                } else {
                    n->first_cluster = 0;
                }
                (void)fat_free_chain(fs, first_new);
            }
            return rc; /* ENOSPC */
        }
        if (have == 0) {
            n->first_cluster = c;
        } else if (fat_set(fs, tail, c) != VFS_OK) {
            (void)fat_free_chain(fs, c);
            return VFS_EIO;
        }
        tail = c;
        have++;
        if (!first_new) {
            first_new = c;
        }
    }

    /* Copy the data cluster by cluster. */
    uint32_t wc = n->first_cluster;
    const uint64_t skip = pos / fs->cluster_bytes;
    for (uint64_t i = 0; i < skip; i++) {
        uint32_t next;
        if (fat_next(fs, wc, &next) != VFS_OK || next == 0) {
            return VFS_EIO;
        }
        wc = next;
    }
    uint64_t in_cluster = pos % fs->cluster_bytes;
    const uint8_t *in = (const uint8_t *)buf;
    uint64_t left = len;
    while (left > 0) {
        uint64_t base;
        if (cluster_to_sector(fs, wc, &base) != VFS_OK) {
            return VFS_EIO;
        }
        const uint64_t sidx = in_cluster / fs->bytes_per_sector;
        const uint32_t soff = (uint32_t)(in_cluster % fs->bytes_per_sector);
        if (sidx >= fs->sectors_per_cluster) {
            uint32_t next;
            if (fat_next(fs, wc, &next) != VFS_OK || next == 0) {
                return VFS_EIO;
            }
            wc = next;
            in_cluster = 0;
            continue;
        }
        uint32_t chunk = fs->bytes_per_sector - soff;
        if (chunk > left) {
            chunk = (uint32_t)left;
        }
        if (soff == 0 && chunk == fs->bytes_per_sector) {
            memcpy(g_sector, in, chunk);
        } else {
            if (block_read(fs->dev, base + sidx, 1, g_sector) != BLOCK_OK) {
                return VFS_EIO;
            }
            memcpy(g_sector + soff, in, chunk);
        }
        if (block_write(fs->dev, base + sidx, 1, g_sector) != BLOCK_OK) {
            return VFS_EIO;
        }
        in += chunk;
        left -= chunk;
        in_cluster += chunk;
        *done += chunk;
    }

    /* Ordering: allocated FAT entries and file data must reach the device
     * before the directory entry that exposes them. */
    if (fat_sync(fs) != VFS_OK) {
        return VFS_EIO;
    }
    if (end > n->size) {
        n->size = end;
        inode->size = end;
        if (fat_update_dirent(fs, n) != VFS_OK) {
            return VFS_EIO;
        }
        if (fat_sync(fs) != VFS_OK) {
            return VFS_EIO;
        }
    }
    return VFS_OK;
}

static int fat_truncate(vfs_superblock_t *sb, vfs_inode_t *inode, uint64_t size)
{
    fat_fs_t *fs = (fat_fs_t *)sb->fs_data;
    fat_node_t *n = (fat_node_t *)inode->fs_data;
    if (n == NULL || (inode->mode & VFS_MODE_DIR)) {
        return VFS_EINVAL;
    }
    if (size == n->size) {
        return VFS_OK;
    }

    /* Growing: extend through the normal write path with zeroed data, so the
     * chain allocation, rollback and metadata ordering are the tested ones. */
    if (size > n->size) {
        static const uint8_t zeros[512];
        while (n->size < size) {
            uint64_t chunk = size - n->size;
            if (chunk > sizeof(zeros)) {
                chunk = sizeof(zeros);
            }
            size_t done = 0;
            int rc = fat_write(sb, inode, n->size, zeros, (size_t)chunk, &done);
            if (rc != VFS_OK) {
                return rc;
            }
            if (done == 0) {
                return VFS_EIO;
            }
        }
        return VFS_OK;
    }

    /* Shrinking to zero: drop the whole chain. */
    if (size == 0) {
        const uint32_t old_cluster = n->first_cluster;
        n->first_cluster = 0;
        n->size = 0;
        inode->size = 0;
        int rc = fat_update_dirent(fs, n);
        if (rc != VFS_OK) {
            return rc;
        }
        if (fat_sync(fs) != VFS_OK) {
            return VFS_EIO;
        }
        if (old_cluster >= 2) {
            if (fat_free_chain(fs, old_cluster) != VFS_OK) {
                return VFS_EIO;
            }
        }
        return fat_sync(fs);
    }

    /* Shrinking inside the chain: keep ceil(size/cluster) clusters. */
    const uint64_t keep = (size + fs->cluster_bytes - 1u) / fs->cluster_bytes;
    uint32_t last = n->first_cluster;
    if (last < 2) {
        return VFS_EIO;
    }
    for (uint64_t i = 1; i < keep; i++) {
        uint32_t next;
        if (fat_next(fs, last, &next) != VFS_OK || next == 0) {
            return VFS_EIO;
        }
        last = next;
    }
    uint32_t tail = 0;
    if (fat_next(fs, last, &tail) != VFS_OK) {
        return VFS_EIO;
    }
    if (fat_set(fs, last, eoc_value(fs)) != VFS_OK) {
        return VFS_EIO;
    }
    n->size = size;
    inode->size = size;
    if (fat_update_dirent(fs, n) != VFS_OK) {
        return VFS_EIO;
    }
    if (fat_sync(fs) != VFS_OK) {
        return VFS_EIO;
    }
    if (tail >= 2) {
        if (fat_free_chain(fs, tail) != VFS_OK) {
            return VFS_EIO;
        }
    }
    return fat_sync(fs);
}

/* Location of logical 32-byte entry `index` of a directory. */
static int fat_entry_location(fat_fs_t *fs, uint32_t dir_cluster, uint64_t index,
                              uint64_t *sector_out, uint32_t *off_out)
{
    if (dir_cluster == 0 && fs->type != 32) {
        const uint64_t byte = index * 32u;
        const uint64_t sector = byte / fs->bytes_per_sector;
        if (sector >= fs->root_dir_sectors) {
            return VFS_EIO;
        }
        *sector_out = fs->reserved + (uint64_t)fs->num_fats * fs->fat_size + sector;
        *off_out = (uint32_t)(byte % fs->bytes_per_sector);
        return VFS_OK;
    }
    const uint32_t entries_per_cluster = fs->cluster_bytes / 32u;
    const uint64_t cluster_index = index / entries_per_cluster;
    const uint32_t entry_in_cluster = (uint32_t)(index % entries_per_cluster);
    uint32_t cluster = dir_cluster;
    for (uint64_t i = 0; i < cluster_index; i++) {
        uint32_t next;
        if (fat_next(fs, cluster, &next) != VFS_OK || next == 0) {
            return VFS_EIO;
        }
        cluster = next;
    }
    uint64_t base;
    if (cluster_to_sector(fs, cluster, &base) != VFS_OK) {
        return VFS_EIO;
    }
    const uint32_t byte = entry_in_cluster * 32u;
    *sector_out = base + byte / fs->bytes_per_sector;
    *off_out = byte % fs->bytes_per_sector;
    return VFS_OK;
}

/* Writes `count` consecutive entries starting at logical `index`. */
static int fat_write_entries(fat_fs_t *fs, uint32_t dir_cluster, uint64_t index,
                             const uint8_t *entries, uint32_t count)
{
    uint32_t i = 0;
    while (i < count) {
        uint64_t sector;
        uint32_t off;
        int rc = fat_entry_location(fs, dir_cluster, index + i, &sector, &off);
        if (rc != VFS_OK) {
            return rc;
        }
        if (block_read(fs->dev, sector, 1, g_sector) != BLOCK_OK) {
            return VFS_EIO;
        }
        while (i < count && off + 32 <= fs->bytes_per_sector) {
            memcpy(g_sector + off, entries + (uint64_t)i * 32u, 32);
            off += 32;
            i++;
        }
        if (block_write(fs->dev, sector, 1, g_sector) != BLOCK_OK) {
            return VFS_EIO;
        }
    }
    return VFS_OK;
}

/* Marks `count` consecutive entries deleted (0xE5) - used for LFN runs. */
static int fat_mark_entries(fat_fs_t *fs, uint32_t dir_cluster, uint64_t index, uint32_t count)
{
    uint32_t i = 0;
    while (i < count) {
        uint64_t sector;
        uint32_t off;
        int rc = fat_entry_location(fs, dir_cluster, index + i, &sector, &off);
        if (rc != VFS_OK) {
            return rc;
        }
        if (block_read(fs->dev, sector, 1, g_sector) != BLOCK_OK) {
            return VFS_EIO;
        }
        while (i < count && off + 32 <= fs->bytes_per_sector) {
            g_sector[off] = 0xE5;
            off += 32;
            i++;
        }
        if (block_write(fs->dev, sector, 1, g_sector) != BLOCK_OK) {
            return VFS_EIO;
        }
    }
    return VFS_OK;
}

static int fat_zero_cluster(fat_fs_t *fs, uint32_t cluster)
{
    uint64_t sector;
    if (cluster_to_sector(fs, cluster, &sector) != VFS_OK) {
        return VFS_EIO;
    }
    memset(g_sector, 0, fs->bytes_per_sector);
    for (uint32_t s = 0; s < fs->sectors_per_cluster; s++) {
        if (block_write(fs->dev, sector + s, 1, g_sector) != BLOCK_OK) {
            return VFS_EIO;
        }
    }
    return VFS_OK;
}

/* Appends one zeroed cluster to a cluster-backed directory. */
static int fat_extend_directory(fat_fs_t *fs, fat_node_t *dir, uint32_t *new_cluster)
{
    if (dir->first_cluster == 0) {
        return VFS_ENOSPC; /* fixed root cannot grow */
    }
    uint32_t newc;
    int rc = fat_alloc_cluster(fs, &newc);
    if (rc != VFS_OK) {
        return rc;
    }
    if (fat_zero_cluster(fs, newc) != VFS_OK) {
        (void)fat_free_chain(fs, newc);
        return VFS_EIO;
    }
    if (fat_sync(fs) != VFS_OK) {
        (void)fat_free_chain(fs, newc);
        return VFS_EIO;
    }
    uint32_t tail = dir->first_cluster;
    uint32_t steps = 0;
    for (;;) {
        uint32_t next;
        if (fat_next(fs, tail, &next) != VFS_OK) {
            (void)fat_free_chain(fs, newc);
            return VFS_EIO;
        }
        if (next == 0) {
            break;
        }
        tail = next;
        if (++steps > fs->cluster_count) {
            (void)fat_free_chain(fs, newc);
            return VFS_EIO;
        }
    }
    if (fat_set(fs, tail, newc) != VFS_OK) {
        (void)fat_free_chain(fs, newc);
        return VFS_EIO;
    }
    if (fat_sync(fs) != VFS_OK) {
        return VFS_EIO;
    }
    *new_cluster = newc;
    return VFS_OK;
}

/* First run of `run_len` free entries; extends a cluster-backed directory when
 * the run reaches its end. Returns the logical start index. */
static int fat_dir_slot_run(fat_fs_t *fs, fat_node_t *dir, uint32_t run_len, uint64_t *index_out)
{
    if (run_len == 0) {
        return VFS_EINVAL;
    }
    uint32_t run = 0;
    uint64_t run_start = 0;
    bool after_end = false;

    if (dir->first_cluster == 0 && fs->type != 32) {
        for (uint32_t s = 0; s < fs->root_dir_sectors; s++) {
            const uint64_t sector = fs->reserved + (uint64_t)fs->num_fats * fs->fat_size + s;
            if (block_read(fs->dev, sector, 1, g_sector) != BLOCK_OK) {
                return VFS_EIO;
            }
            for (uint32_t off = 0; off + 32 <= fs->bytes_per_sector; off += 32) {
                const uint64_t index = ((uint64_t)s * fs->bytes_per_sector + off) / 32u;
                if (g_sector[off] == 0x00) {
                    after_end = true;
                }
                const bool free = after_end || g_sector[off] == 0xE5 || g_sector[off] == 0x00;
                if (free) {
                    if (run == 0) {
                        run_start = index;
                    }
                    if (++run == run_len) {
                        *index_out = run_start;
                        return VFS_OK;
                    }
                } else {
                    run = 0;
                }
            }
        }
        return VFS_ENOSPC;
    }

    uint32_t cluster = dir->first_cluster;
    uint32_t steps = 0;
    uint64_t base_index = 0;
    for (;;) {
        if (cluster < 2 || cluster >= fs->cluster_count + 2u) {
            return VFS_EIO;
        }
        uint64_t sector;
        if (cluster_to_sector(fs, cluster, &sector) != VFS_OK) {
            return VFS_EIO;
        }
        for (uint32_t s = 0; s < fs->sectors_per_cluster; s++) {
            if (block_read(fs->dev, sector + s, 1, g_sector) != BLOCK_OK) {
                return VFS_EIO;
            }
            for (uint32_t off = 0; off + 32 <= fs->bytes_per_sector; off += 32) {
                const uint64_t index = base_index + ((uint64_t)s * fs->bytes_per_sector + off) / 32u;
                if (g_sector[off] == 0x00) {
                    after_end = true;
                }
                const bool free = after_end || g_sector[off] == 0xE5 || g_sector[off] == 0x00;
                if (free) {
                    if (run == 0) {
                        run_start = index;
                    }
                    if (++run == run_len) {
                        *index_out = run_start;
                        return VFS_OK;
                    }
                } else {
                    run = 0;
                }
            }
        }
        base_index += (uint64_t)fs->sectors_per_cluster * fs->bytes_per_sector / 32u;
        uint32_t next;
        if (fat_next(fs, cluster, &next) != VFS_OK) {
            return VFS_EIO;
        }
        if (next == 0) {
            uint32_t newc;
            int rc = fat_extend_directory(fs, dir, &newc);
            if (rc != VFS_OK) {
                return rc;
            }
            cluster = newc;
        } else {
            cluster = next;
        }
        if (++steps > FAT_MAX_DIR_CLUSTERS) {
            return VFS_EIO;
        }
    }
}

typedef struct {
    uint8_t short_name[11];
    char    lfn[VFS_NAME_MAX];
    uint32_t lfn_entries;
    uint32_t slots;
} fat_name_plan_t;

typedef struct {
    const uint8_t *name11;
    bool found;
} short_check_ctx_t;

static int short_check_cb(void *ctx, const fat_dirent_t *ent)
{
    short_check_ctx_t *c = (short_check_ctx_t *)ctx;
    if (memcmp(ent->short_name, c->name11, 11) == 0) {
        c->found = true;
        return 1;
    }
    return 0;
}

static bool short_name_taken(fat_fs_t *fs, uint32_t dir_cluster, const uint8_t name11[11])
{
    short_check_ctx_t ctx;
    ctx.name11 = name11;
    ctx.found = false;
    (void)fat_iterate(fs, dir_cluster, short_check_cb, &ctx);
    return ctx.found;
}

/* Decides the on-disk name: a plain 8.3 short name when possible, otherwise a
 * generated unique short name plus LFN entries carrying the real name. */
static int fat_plan_name(fat_fs_t *fs, uint32_t dir_cluster, const char *name, fat_name_plan_t *plan)
{
    memset(plan, 0, sizeof(*plan));
    const size_t len = strlen(name);
    if (len == 0 || len >= VFS_NAME_MAX) {
        return VFS_EINVAL;
    }
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) {
        return VFS_EINVAL;
    }
    for (size_t i = 0; i < len; i++) {
        const unsigned char c = (unsigned char)name[i];
        if (c < 0x20 || c > 0x7E) {
            return VFS_EINVAL; /* non-ASCII names are not supported */
        }
        if (strchr("\\/:*?\"<>|", c)) {
            return VFS_EINVAL;
        }
    }
    if (name[len - 1] == '.' || name[len - 1] == ' ') {
        return VFS_EINVAL;
    }

    const char *dot = strrchr(name, '.');
    const size_t blen = dot ? (size_t)(dot - name) : len;
    const size_t elen = dot ? len - blen - 1 : 0;
    if (blen == 0 || blen > 255) {
        return VFS_EINVAL;
    }

    bool plain = blen <= 8 && elen <= 3;
    for (size_t i = 0; plain && i < blen; i++) {
        const char c = name[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) {
            plain = false;
        }
    }
    for (size_t i = 0; plain && i < elen; i++) {
        const char c = dot[1 + i];
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) {
            plain = false;
        }
    }

    uint8_t candidate[11];
    memset(candidate, ' ', 11);
    if (plain) {
        memcpy(candidate, name, blen);
        if (elen) {
            memcpy(candidate + 8, dot + 1, elen);
        }
        if (!short_name_taken(fs, dir_cluster, candidate)) {
            memcpy(plan->short_name, candidate, 11);
            plan->slots = 1;
            return VFS_OK;
        }
    }

    char stem[9];
    size_t si = 0;
    for (size_t i = 0; i < blen && si < 6; i++) {
        char c = name[i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-')) c = '_';
        stem[si++] = c;
    }
    if (si == 0) {
        stem[si++] = 'F';
    }
    stem[si] = '\0';
    char ext[4] = { 0 };
    for (size_t i = 0; i < elen && i < 3; i++) {
        char c = dot[1 + i];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))) c = '_';
        ext[i] = c;
    }

    for (uint32_t n = 1; n < 1000; n++) {
        char suffix[6];
        uint32_t sj = 0;
        suffix[sj++] = '~';
        char num[4];
        uint32_t ni = 0;
        for (uint32_t v = n; v; v /= 10) num[ni++] = (char)('0' + v % 10);
        while (ni) suffix[sj++] = num[--ni];
        suffix[sj] = '\0';

        memset(candidate, ' ', 11);
        const size_t keep = 8 - sj;
        size_t pos = 0;
        for (size_t i = 0; i < si && pos < keep; i++) candidate[pos++] = (uint8_t)stem[i];
        for (uint32_t i = 0; i < sj; i++) candidate[pos++] = (uint8_t)suffix[i];
        for (uint32_t i = 0; i < 3; i++) candidate[8 + i] = (uint8_t)ext[i];

        if (!short_name_taken(fs, dir_cluster, candidate)) {
            memcpy(plan->short_name, candidate, 11);
            strncpy(plan->lfn, name, VFS_NAME_MAX - 1);
            plan->lfn_entries = (uint32_t)((len + 12) / 13);
            plan->slots = plan->lfn_entries + 1;
            return VFS_OK;
        }
    }
    return VFS_EINVAL;
}

/* Serializes a plan into LFN entries followed by the short entry. */
static void fat_build_entries(fat_fs_t *fs, const fat_name_plan_t *plan, uint8_t attr,
                              uint32_t cluster, uint32_t size, uint8_t *out)
{
    memset(out, 0, (size_t)plan->slots * 32u);
    if (plan->lfn_entries > 0) {
        uint16_t chars[260];
        const size_t len = strlen(plan->lfn);
        for (size_t i = 0; i < len; i++) {
            chars[i] = (uint16_t)(unsigned char)plan->lfn[i];
        }
        chars[len] = 0;
        const size_t total = (size_t)plan->lfn_entries * 13u;
        for (size_t i = len + 1; i < total; i++) {
            chars[i] = 0xFFFF;
        }
        const uint8_t sum = lfn_checksum(plan->short_name);
        static const uint8_t offs[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
        for (uint32_t seq = plan->lfn_entries; seq >= 1; seq--) {
            uint8_t *e = out + (uint64_t)(plan->lfn_entries - seq) * 32u;
            e[0] = (uint8_t)(seq | (seq == plan->lfn_entries ? 0x40u : 0u));
            e[11] = 0x0F;
            e[13] = sum;
            for (uint32_t i = 0; i < 13; i++) {
                const uint16_t c = chars[(seq - 1) * 13u + i];
                e[offs[i]] = (uint8_t)(c & 0xFFu);
                e[offs[i] + 1] = (uint8_t)(c >> 8);
            }
        }
    }
    uint8_t *e = out + (uint64_t)plan->lfn_entries * 32u;
    memcpy(e, plan->short_name, 11);
    e[11] = attr;
    const uint16_t lo = (uint16_t)(cluster & 0xFFFFu);
    memcpy(e + 26, &lo, 2);
    if (fs->type == 32) {
        const uint16_t hi = (uint16_t)((cluster >> 16) & 0xFFFFu);
        memcpy(e + 20, &hi, 2);
    }
    const uint32_t sz = size;
    memcpy(e + 28, &sz, 4);
}

static int fat_create(vfs_superblock_t *sb, vfs_inode_t *dir, const char *name,
                      uint32_t mode, vfs_inode_t **out)
{
    (void)mode;
    fat_fs_t *fs = (fat_fs_t *)sb->fs_data;
    fat_node_t *dn = (fat_node_t *)dir->fs_data;
    if (dn == NULL || (dir->mode & VFS_MODE_DIR) == 0) {
        return VFS_ENOTDIR;
    }

    fat_name_plan_t plan;
    int rc = fat_plan_name(fs, dn->first_cluster, name, &plan);
    if (rc != VFS_OK) {
        return rc;
    }
    uint64_t index = 0;
    rc = fat_dir_slot_run(fs, dn, plan.slots, &index);
    if (rc != VFS_OK) {
        return rc;
    }
    uint8_t entries[(20 + 1) * 32];
    fat_build_entries(fs, &plan, FAT_ATTR_ARCHIVE, 0, 0, entries);
    rc = fat_write_entries(fs, dn->first_cluster, index, entries, plan.slots);
    if (rc != VFS_OK) {
        return rc;
    }
    if (fat_sync(fs) != VFS_OK) {
        return VFS_EIO;
    }

    uint64_t sector = 0;
    uint32_t off = 0;
    if (fat_entry_location(fs, dn->first_cluster, index + plan.lfn_entries, &sector, &off) != VFS_OK) {
        return VFS_EIO;
    }
    fat_entry_info_t info;
    memset(&info, 0, sizeof(info));
    info.attr = FAT_ATTR_ARCHIVE;
    info.sector = sector;
    info.offset = off;
    info.index = index + plan.lfn_entries;
    info.lfn_count = (uint8_t)plan.lfn_entries;
    info.has_lfn = plan.lfn_entries > 0;
    info.parent_cluster = dn->first_cluster;
    vfs_inode_t *inode = make_inode(fs, sb, &info);
    if (inode == NULL) {
        return VFS_ENOMEM;
    }
    *out = inode;
    return VFS_OK;
}

static int fat_mkdir(vfs_superblock_t *sb, vfs_inode_t *dir, const char *name,
                     uint32_t mode, vfs_inode_t **out)
{
    (void)mode;
    fat_fs_t *fs = (fat_fs_t *)sb->fs_data;
    fat_node_t *dn = (fat_node_t *)dir->fs_data;
    if (dn == NULL || (dir->mode & VFS_MODE_DIR) == 0) {
        return VFS_ENOTDIR;
    }

    fat_name_plan_t plan;
    int rc = fat_plan_name(fs, dn->first_cluster, name, &plan);
    if (rc != VFS_OK) {
        return rc;
    }

    lookup_ctx_t lk;
    memset(&lk, 0, sizeof(lk));
    lk.name = name;
    rc = fat_iterate(fs, dn->first_cluster, lookup_cb, &lk);
    if (rc != VFS_OK) {
        return rc;
    }
    if (lk.found) {
        return VFS_EEXIST;
    }

    uint32_t cluster;
    rc = fat_alloc_cluster(fs, &cluster);
    if (rc != VFS_OK) {
        return rc;
    }
    if (fat_zero_cluster(fs, cluster) != VFS_OK) {
        (void)fat_free_chain(fs, cluster);
        return VFS_EIO;
    }
    uint64_t csector;
    if (cluster_to_sector(fs, cluster, &csector) != VFS_OK ||
        block_read(fs->dev, csector, 1, g_sector) != BLOCK_OK) {
        (void)fat_free_chain(fs, cluster);
        return VFS_EIO;
    }
    memset(g_sector, 0, fs->bytes_per_sector);
    uint8_t *dot = g_sector;
    memset(dot, ' ', 11);
    dot[0] = '.';
    dot[11] = FAT_ATTR_DIR;
    uint16_t lo = (uint16_t)(cluster & 0xFFFFu);
    memcpy(dot + 26, &lo, 2);
    if (fs->type == 32) {
        uint16_t hi = (uint16_t)((cluster >> 16) & 0xFFFFu);
        memcpy(dot + 20, &hi, 2);
    }
    uint8_t *dotdot = g_sector + 32;
    memset(dotdot, ' ', 11);
    dotdot[0] = '.';
    dotdot[1] = '.';
    dotdot[11] = FAT_ATTR_DIR;
    lo = (uint16_t)(dn->first_cluster & 0xFFFFu);
    memcpy(dotdot + 26, &lo, 2);
    if (fs->type == 32) {
        uint16_t hi = (uint16_t)((dn->first_cluster >> 16) & 0xFFFFu);
        memcpy(dotdot + 20, &hi, 2);
    }
    if (block_write(fs->dev, csector, 1, g_sector) != BLOCK_OK) {
        (void)fat_free_chain(fs, cluster);
        return VFS_EIO;
    }
    if (fat_sync(fs) != VFS_OK) {
        (void)fat_free_chain(fs, cluster);
        return VFS_EIO;
    }

    uint64_t index = 0;
    rc = fat_dir_slot_run(fs, dn, plan.slots, &index);
    if (rc != VFS_OK) {
        (void)fat_free_chain(fs, cluster);
        return rc;
    }
    uint8_t entries[(20 + 1) * 32];
    fat_build_entries(fs, &plan, FAT_ATTR_DIR, cluster, 0, entries);
    rc = fat_write_entries(fs, dn->first_cluster, index, entries, plan.slots);
    if (rc != VFS_OK) {
        (void)fat_free_chain(fs, cluster);
        return rc;
    }
    if (fat_sync(fs) != VFS_OK) {
        return VFS_EIO;
    }

    uint64_t sector = 0;
    uint32_t off = 0;
    if (fat_entry_location(fs, dn->first_cluster, index + plan.lfn_entries, &sector, &off) != VFS_OK) {
        return VFS_EIO;
    }
    fat_entry_info_t info;
    memset(&info, 0, sizeof(info));
    info.cluster = cluster;
    info.is_dir = true;
    info.attr = FAT_ATTR_DIR;
    info.sector = sector;
    info.offset = off;
    info.index = index + plan.lfn_entries;
    info.lfn_count = (uint8_t)plan.lfn_entries;
    info.has_lfn = plan.lfn_entries > 0;
    info.parent_cluster = dn->first_cluster;
    vfs_inode_t *inode = make_inode(fs, sb, &info);
    if (inode == NULL) {
        return VFS_ENOMEM;
    }
    *out = inode;
    return VFS_OK;
}
/* Marks the 32-byte entry (and its long-name run) as deleted, then flushes. */
static int dirent_delete(fat_fs_t *fs, fat_node_t *n)
{
    if (n->has_lfn) {
        int rc = fat_mark_entries(fs, n->parent_cluster,
                                  n->dirent_index - n->lfn_count,
                                  (uint32_t)n->lfn_count + 1u);
        if (rc != VFS_OK) {
            return rc;
        }
    } else {
        if (block_read(fs->dev, n->dirent_sector, 1, g_sector) != BLOCK_OK) {
            return VFS_EIO;
        }
        g_sector[n->dirent_offset] = 0xE5;
        if (block_write(fs->dev, n->dirent_sector, 1, g_sector) != BLOCK_OK) {
            return VFS_EIO;
        }
    }
    return fat_sync(fs);
}

static int fat_unlink(vfs_superblock_t *sb, vfs_inode_t *inode)
{
    fat_fs_t *fs = (fat_fs_t *)sb->fs_data;
    fat_node_t *n = (fat_node_t *)inode->fs_data;
    if (n == NULL || (inode->mode & VFS_MODE_DIR)) {
        return VFS_EINVAL;
    }
    if (n->dirent_sector == 0 && n->dirent_offset == 0) {
        return VFS_EBUSY; /* root */
    }
    /* Never release a corrupted chain. */
    if (n->first_cluster >= 2 &&
        fat_chain_check(fs, n->first_cluster, (uint32_t)fs->cluster_count) != VFS_OK) {
        return VFS_EIO;
    }

    /* Order: entry first, flush, then release the chain, flush. */
    int rc = dirent_delete(fs, n);
    if (rc != VFS_OK) {
        return rc;
    }
    if (n->first_cluster >= 2) {
        if (fat_free_chain(fs, n->first_cluster) != VFS_OK) {
            return VFS_EIO;
        }
    }
    n->first_cluster = 0;
    n->size = 0;
    inode->size = 0;
    return fat_sync(fs);
}

typedef struct {
    bool nonempty;
} nonempty_ctx_t;

static int nonempty_cb(void *ctx, const fat_dirent_t *ent)
{
    (void)ent;
    ((nonempty_ctx_t *)ctx)->nonempty = true;
    return 1; /* stop at the first real entry */
}

static int fat_rmdir(vfs_superblock_t *sb, vfs_inode_t *inode)
{
    fat_fs_t *fs = (fat_fs_t *)sb->fs_data;
    fat_node_t *n = (fat_node_t *)inode->fs_data;
    if (n == NULL || (inode->mode & VFS_MODE_DIR) == 0) {
        return VFS_EINVAL;
    }
    if (n->dirent_sector == 0 && n->dirent_offset == 0) {
        return VFS_EBUSY; /* FAT12/16/32 root */
    }

    nonempty_ctx_t ctx = { false };
    int rc = fat_iterate(fs, n->first_cluster, nonempty_cb, &ctx);
    if (rc != VFS_OK) {
        return rc;
    }
    if (ctx.nonempty) {
        return VFS_ENOTEMPTY;
    }
    if (n->first_cluster < 2 ||
        fat_chain_check(fs, n->first_cluster, (uint32_t)fs->cluster_count) != VFS_OK) {
        return VFS_EIO;
    }

    rc = dirent_delete(fs, n);
    if (rc != VFS_OK) {
        return rc;
    }
    if (fat_free_chain(fs, n->first_cluster) != VFS_OK) {
        return VFS_EIO;
    }
    n->first_cluster = 0;
    n->size = 0;
    inode->size = 0;
    return fat_sync(fs);
}

/* ---------------------------------------------------------------- */
/* Rename (M5 stage 4.4, LFN aware since 5)                          */
/* ---------------------------------------------------------------- */
static int fat_parent_cluster(fat_fs_t *fs, uint32_t dir_cluster, uint32_t *parent)
{
    uint64_t sector;
    if (cluster_to_sector(fs, dir_cluster, &sector) != VFS_OK) {
        return VFS_EIO;
    }
    if (block_read(fs->dev, sector, 1, g_sector) != BLOCK_OK) {
        return VFS_EIO;
    }
    for (uint32_t off = 0; off + 32 <= fs->bytes_per_sector; off += 32) {
        const uint8_t *e = g_sector + off;
        if (e[0] == 0x00) {
            break;
        }
        if (e[0] == '.' && e[1] == '.' && e[2] == ' ') {
            uint32_t cluster = rd16(e + 26);
            if (fs->type == 32) {
                cluster |= (uint32_t)rd16(e + 20) << 16;
            }
            *parent = cluster;
            return VFS_OK;
        }
    }
    return VFS_EIO;
}

/* True when `candidate` is `start` or one of its ancestors. A broken or
 * cyclic parent chain is treated as unsafe (true). */
static bool fat_dir_is_ancestor_or_self(fat_fs_t *fs, uint32_t candidate, uint32_t start)
{
    uint32_t cur = start;
    for (uint32_t steps = 0; steps <= fs->cluster_count; steps++) {
        if (cur == candidate) {
            return true;
        }
        if (cur == 0) {
            return false; /* FAT12/16 fixed root */
        }
        if (fs->type == 32 && cur == fs->root_cluster) {
            return false; /* FAT32 root */
        }
        uint32_t parent = 0;
        if (fat_parent_cluster(fs, cur, &parent) != VFS_OK) {
            return true;
        }
        cur = parent;
    }
    return true; /* cycle or too deep */
}

static int fat_set_dotdot(fat_fs_t *fs, uint32_t dir_cluster, uint32_t new_parent)
{
    uint64_t sector;
    if (cluster_to_sector(fs, dir_cluster, &sector) != VFS_OK) {
        return VFS_EIO;
    }
    if (block_read(fs->dev, sector, 1, g_sector) != BLOCK_OK) {
        return VFS_EIO;
    }
    uint8_t *e = NULL;
    for (uint32_t off = 0; off + 32 <= fs->bytes_per_sector; off += 32) {
        if (g_sector[off] == '.' && g_sector[off + 1] == '.' && g_sector[off + 2] == ' ') {
            e = g_sector + off;
            break;
        }
    }
    if (e == NULL) {
        return VFS_EIO;
    }
    uint16_t lo = (uint16_t)(new_parent & 0xFFFFu);
    memcpy(e + 26, &lo, 2);
    if (fs->type == 32) {
        uint16_t hi = (uint16_t)(new_parent >> 16);
        memcpy(e + 20, &hi, 2);
    }
    return block_write(fs->dev, sector, 1, g_sector) == BLOCK_OK ? VFS_OK : VFS_EIO;
}

typedef struct {
    const char *display_name; /* "BASE.EXT" */
    uint64_t skip_index;
    bool found;
} dup_ctx_t;

static int dup_cb(void *ctx, const fat_dirent_t *ent)
{
    dup_ctx_t *d = (dup_ctx_t *)ctx;
    if (ent->index == d->skip_index) {
        return 0; /* the source itself */
    }
    if (strcasecmp(ent->name, d->display_name) == 0) {
        d->found = true;
        return 1;
    }
    return 0;
}

static int fat_rename(vfs_superblock_t *sb, vfs_inode_t *src_dir, vfs_inode_t *src,
                      vfs_inode_t *dst_dir, const char *dst_name)
{
    fat_fs_t *fs = (fat_fs_t *)sb->fs_data;
    fat_node_t *sn = (fat_node_t *)src->fs_data;
    fat_node_t *dn = (fat_node_t *)dst_dir->fs_data;
    if (sn == NULL || dn == NULL) {
        return VFS_EINVAL;
    }
    if ((dst_dir->mode & VFS_MODE_DIR) == 0) {
        return VFS_ENOTDIR;
    }
    if (sn->dirent_sector == 0 && sn->dirent_offset == 0) {
        return VFS_EBUSY; /* root */
    }

    fat_name_plan_t plan;
    int rc = fat_plan_name(fs, dn->first_cluster, dst_name, &plan);
    if (rc != VFS_OK) {
        return rc;
    }

    if (src->mode & VFS_MODE_DIR) {
        if (fat_dir_is_ancestor_or_self(fs, sn->first_cluster, dn->first_cluster)) {
            return VFS_EINVAL; /* into itself or a descendant */
        }
    }

    dup_ctx_t dup;
    dup.display_name = dst_name;
    dup.skip_index = sn->dirent_index;
    dup.found = false;
    rc = fat_iterate(fs, dn->first_cluster, dup_cb, &dup);
    if (rc != VFS_OK) {
        return rc;
    }
    if (dup.found) {
        return VFS_EEXIST;
    }

    /* Preserve the whole source entry (attributes, timestamps, cluster, size). */
    if (block_read(fs->dev, sn->dirent_sector, 1, g_sector) != BLOCK_OK) {
        return VFS_EIO;
    }
    uint8_t entry[32];
    memcpy(entry, g_sector + sn->dirent_offset, 32);

    /* Same directory, both names plain 8.3: rename in place, no duplicate. */
    if (src_dir == dst_dir && sn->lfn_count == 0 && plan.lfn_entries == 0) {
        memcpy(entry, plan.short_name, 11);
        memcpy(g_sector + sn->dirent_offset, entry, 32);
        if (block_write(fs->dev, sn->dirent_sector, 1, g_sector) != BLOCK_OK) {
            return VFS_EIO;
        }
        return fat_sync(fs);
    }

    /* 1-3. Establish and flush the destination entry (LFN run + short entry). */
    uint64_t index = 0;
    rc = fat_dir_slot_run(fs, dn, plan.slots, &index);
    if (rc != VFS_OK) {
        return rc;
    }
    uint8_t entries[(20 + 1) * 32];
    fat_build_entries(fs, &plan, (uint8_t)(sn->attr & 0x3Fu), sn->first_cluster,
                      (uint32_t)sn->size, entries);
    memcpy(entries + (uint64_t)plan.lfn_entries * 32u + 12, entry + 12, 14); /* timestamps */
    rc = fat_write_entries(fs, dn->first_cluster, index, entries, plan.slots);
    if (rc != VFS_OK) {
        return rc;
    }
    if (fat_sync(fs) != VFS_OK) {
        return VFS_EIO;
    }

    /* 4-5. a moved directory must point ".." at its new parent. */
    if (src->mode & VFS_MODE_DIR) {
        if (fat_set_dotdot(fs, sn->first_cluster, dn->first_cluster) != VFS_OK) {
            return VFS_EIO;
        }
        if (fat_sync(fs) != VFS_OK) {
            return VFS_EIO;
        }
    }

    /* 6-7. remove the source (long-name run included) and flush. */
    rc = fat_mark_entries(fs, sn->parent_cluster,
                          sn->dirent_index - sn->lfn_count,
                          (uint32_t)sn->lfn_count + 1u);
    if (rc != VFS_OK) {
        return rc;
    }
    if (fat_sync(fs) != VFS_OK) {
        return VFS_EIO;
    }

    sn->parent_cluster = dn->first_cluster;
    sn->dirent_index = index + plan.lfn_entries;
    sn->lfn_count = (uint8_t)plan.lfn_entries;
    sn->has_lfn = plan.lfn_entries > 0;
    if (fat_entry_location(fs, dn->first_cluster, sn->dirent_index,
                           &sn->dirent_sector, &sn->dirent_offset) != VFS_OK) {
        return VFS_EIO;
    }
    return VFS_OK;
}
/* ---------------------------------------------------------------- */
/* Integrity checker (M5 stage 5): detection only                   */
/* ---------------------------------------------------------------- */
static bool bit_get(const uint8_t *map, uint32_t i)
{
    return (map[i >> 3] & (1u << (i & 7u))) != 0;
}

static void bit_set(uint8_t *map, uint32_t i)
{
    map[i >> 3] |= (uint8_t)(1u << (i & 7u));
}

typedef struct {
    fat_fs_t *fs;
    uint8_t *reachable;
    vfs_fsck_t *out;
    uint32_t *pending;
    uint32_t pending_count;
    uint32_t pending_max;
} fsck_ctx_t;

/* Marks a chain reachable; returns VFS_OK unless the chain is unusable. */
static int fsck_mark_chain(fsck_ctx_t *c, uint32_t start)
{
    uint32_t cluster = start;
    uint32_t steps = 0;
    if (cluster < 2) {
        return VFS_OK;
    }
    while (cluster >= 2) {
        if (cluster >= c->fs->cluster_count + 2u) {
            c->out->invalid_entries++;
            return VFS_OK;
        }
        if (bit_get(c->reachable, cluster)) {
            c->out->cross_linked++;
            return VFS_OK;
        }
        bit_set(c->reachable, cluster);
        uint32_t next;
        if (fat_next(c->fs, cluster, &next) != VFS_OK) {
            c->out->invalid_entries++;
            return VFS_OK;
        }
        if (next == 0) {
            break;
        }
        cluster = next;
        if (++steps > c->fs->cluster_count) {
            c->out->invalid_entries++;
            break;
        }
    }
    return VFS_OK;
}

static int fsck_entry_cb(void *ctx, const fat_dirent_t *ent)
{
    fsck_ctx_t *c = (fsck_ctx_t *)ctx;
    if (ent->attr & FAT_ATTR_DIR) {
        c->out->dirs++;
        if (ent->cluster < 2 || ent->cluster >= c->fs->cluster_count + 2u) {
            c->out->invalid_entries++;
            return 0;
        }
        if (bit_get(c->reachable, ent->cluster)) {
            c->out->cross_linked++;
            return 0;
        }
        if (c->pending_count < c->pending_max) {
            c->pending[c->pending_count++] = ent->cluster;
        } else {
            c->out->invalid_entries++;
        }
    } else {
        c->out->files++;
        if (ent->size > 0) {
            if (ent->cluster < 2 || ent->cluster >= c->fs->cluster_count + 2u) {
                c->out->invalid_entries++;
                return 0;
            }
            (void)fsck_mark_chain(c, ent->cluster);
        }
    }
    return 0;
}

static int fat_fsck(vfs_superblock_t *sb, vfs_fsck_t *out)
{
    fat_fs_t *fs = (fat_fs_t *)sb->fs_data;
    memset(out, 0, sizeof(*out));

    const uint32_t entries = (uint32_t)fs->cluster_count + 2u;
    const size_t map_bytes = (entries + 7u) / 8u;
    uint8_t *allocated = (uint8_t *)kzalloc(map_bytes);
    uint8_t *reachable = (uint8_t *)kzalloc(map_bytes);
    uint32_t *pending = (uint32_t *)kmalloc(sizeof(uint32_t) * 256u);
    if (allocated == NULL || reachable == NULL || pending == NULL) {
        kfree(allocated);
        kfree(reachable);
        kfree(pending);
        return VFS_ENOMEM;
    }

    /* Pass 1: allocation state from the FAT. */
    for (uint32_t c = 2; c < entries; c++) {
        uint32_t v;
        if (fat_entry(fs, c, &v) != VFS_OK) {
            out->invalid_entries++;
            continue;
        }
        if (v == 0) {
            out->free_clusters++;
        } else if (v == 1 || (fs->type == 12 && v == 0xFF7u) ||
                   (fs->type == 16 && v == 0xFFF7u) ||
                   (fs->type == 32 && (v & 0x0FFFFFFFu) == 0x0FFFFFF7u)) {
            out->bad_clusters++;
            bit_set(allocated, c);
        } else if (fat_is_eoc(fs, v) || v < entries) {
            out->used_clusters++;
            bit_set(allocated, c);
        } else {
            out->invalid_entries++;
            bit_set(allocated, c);
        }
    }

    /* Pass 2: reachability from the directory tree. */
    fsck_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.fs = fs;
    ctx.reachable = reachable;
    ctx.out = out;
    ctx.pending = pending;
    ctx.pending_max = 256;
    ctx.pending[ctx.pending_count++] = fs->type == 32 ? fs->root_cluster : 0;

    uint32_t guard = 0;
    while (ctx.pending_count > 0 && guard++ < 4096u) {
        uint32_t dir = ctx.pending[--ctx.pending_count];
        (void)fsck_mark_chain(&ctx, dir);
        if (fat_iterate(fs, dir, fsck_entry_cb, &ctx) != VFS_OK) {
            out->invalid_entries++;
        }
    }
    out->dirs++; /* the root itself */

    /* Orphans: allocated in the FAT but unreachable. */
    for (uint32_t c = 2; c < entries; c++) {
        if (bit_get(allocated, c) && !bit_get(reachable, c)) {
            out->orphan_clusters++;
        }
    }

    /* FAT copies must agree. */
    if (fs->num_fats >= 2) {
        uint8_t *second = (uint8_t *)kmalloc(fs->bytes_per_sector);
        if (second != NULL) {
            for (uint32_t s = 0; s < fs->fat_size; s++) {
                if (block_read(fs->dev, fs->reserved + s, 1, second) != BLOCK_OK ||
                    block_read(fs->dev, fs->reserved + fs->fat_size + s, 1, g_sector) != BLOCK_OK) {
                    out->invalid_entries++;
                    break;
                }
                if (memcmp(second, g_sector, fs->bytes_per_sector) != 0) {
                    out->fat_mismatches++;
                }
            }
            kfree(second);
        }
    }

    out->clean = out->orphan_clusters == 0 && out->cross_linked == 0 &&
                 out->invalid_entries == 0 && out->bad_clusters == 0 &&
                 out->fat_mismatches == 0;
    kfree(allocated);
    kfree(reachable);
    kfree(pending);
    return VFS_OK;
}
static const vfs_ops_t g_fat_ops = {
    .name = "fat",
    .mount = fat_mount,
    .unmount = fat_unmount,
    .lookup = fat_lookup,
    .readdir = fat_readdir,
    .read = fat_read,
    .write = fat_write,
    .create = fat_create,
    .mkdir = fat_mkdir,
    .truncate = fat_truncate,
    .unlink = fat_unlink,
    .rmdir = fat_rmdir,
    .rename = fat_rename,
    .fsck = fat_fsck,
    .put_inode = fat_put_inode,
};

int fat_register(void)
{
    return vfs_register(&g_fat_ops);
}

