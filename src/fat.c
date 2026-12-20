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
} fat_fs_t;

typedef struct {
    uint32_t first_cluster; /* 0 = fixed root directory (FAT12/16) */
    uint64_t size;
    uint8_t  attr;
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
static vfs_inode_t *make_inode(fat_fs_t *fs, vfs_superblock_t *sb, uint32_t cluster,
                              bool is_dir, uint64_t size, uint8_t attr)
{
    vfs_inode_t *inode = (vfs_inode_t *)kzalloc(sizeof(vfs_inode_t));
    fat_node_t *node = (fat_node_t *)kzalloc(sizeof(fat_node_t));
    if (!inode || !node) {
        kfree(inode);
        kfree(node);
        return NULL;
    }
    node->first_cluster = cluster;
    node->size = size;
    node->attr = attr;
    inode->ino = cluster;
    inode->mode = is_dir ? VFS_MODE_DIR : VFS_MODE_FILE;
    inode->size = size;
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
    vfs_inode_t *inode = make_inode(fs, sb, ctx.cluster, ctx.is_dir, ctx.size, ctx.attr);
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

    sb->fs_data = fs;
    sb->root = make_inode(fs, sb, fs->type == 32 ? fs->root_cluster : 0, true, 0,
                          FAT_ATTR_DIR);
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

static const vfs_ops_t g_fat_ops = {
    .name = "fat",
    .mount = fat_mount,
    .unmount = fat_unmount,
    .lookup = fat_lookup,
    .readdir = fat_readdir,
    .read = fat_read,
    .put_inode = fat_put_inode,
};

int fat_register(void)
{
    return vfs_register(&g_fat_ops);
}

