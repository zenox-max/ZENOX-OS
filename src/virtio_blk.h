#pragma once
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Initializes the first virtio-blk PCI device and registers it with the block
 * layer. Returns true when a device was found and is usable. */
bool     virtio_blk_init(void);
bool     virtio_blk_present(void);
uint16_t virtio_blk_queue_size(void);
uint64_t virtio_blk_features(void);
uint64_t virtio_blk_capacity_sectors(void);
uint64_t virtio_blk_timeouts(void);
const char *virtio_blk_error(void);

#ifdef __cplusplus
}
#endif
