#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "block.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Development root filesystem: the first GPT disk found, partition 1 (or 0
 * for single-partition disks), mounted at "/". One static partition table owns
 * the mounted block device for the lifetime of the system (a mount must never
 * outlive its device description).
 */
int  rootfs_mount(void);
bool rootfs_ready(void);
block_device_t *rootfs_device(void);

#ifdef __cplusplus
}
#endif
