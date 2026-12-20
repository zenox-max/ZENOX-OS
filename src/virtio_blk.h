#pragma once
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Initializes every supported virtio-blk PCI device (up to the internal
 * limit) and registers each with the block layer. Returns the device count. */
uint32_t virtio_blk_init(void);
uint32_t virtio_blk_count(void);
bool     virtio_blk_present(uint32_t index);
uint16_t virtio_blk_queue_size(uint32_t index);
uint64_t virtio_blk_features(uint32_t index);
uint64_t virtio_blk_timeouts(uint32_t index);
const char *virtio_blk_error(uint32_t index);

/* Test-only fault injection (never enabled by production code). */
void virtio_blk_test_flush_error(uint32_t index, bool enable);
void virtio_blk_test_flush_timeout(uint32_t index, bool enable);

#ifdef __cplusplus
}
#endif
