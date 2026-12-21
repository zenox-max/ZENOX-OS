#include "rootfs.h"
#include "partition.h"
#include "vfs.h"

static partition_table_t g_table;
static bool g_ready;

static bool root_already_mounted(void)
{
    for (uint32_t i = 0; i < vfs_mount_count(); i++) {
        const vfs_mount_t *m = vfs_mount_at(i);
        if (m != NULL && m->path[0] == '/' && m->path[1] == '\0') {
            return true;
        }
    }
    return false;
}

int rootfs_mount(void)
{
    if (g_ready) {
        return VFS_OK;
    }
    if (root_already_mounted()) {
        g_ready = true; /* mounted by an earlier caller */
        return VFS_OK;
    }
    for (uint32_t d = 0; d < block_count(); d++) {
        block_device_t *disk = block_get(d);
        if (disk == NULL || disk->sector_count < 2) {
            continue;
        }
        if (partition_scan(disk, &g_table) != PART_OK) {
            continue;
        }
        const uint32_t preferred = g_table.count > 1 ? 1u : 0u;
        if (vfs_mount(&g_table.parts[preferred].dev, "/", "fat") == VFS_OK) {
            g_ready = true;
            return VFS_OK;
        }
    }
    return VFS_EIO;
}

bool rootfs_ready(void)
{
    return g_ready;
}

block_device_t *rootfs_device(void)
{
    return g_ready ? &g_table.parts[g_table.count > 1 ? 1u : 0u].dev : NULL;
}
