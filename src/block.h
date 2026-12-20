#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BLOCK_MAX_DEVICES 4
#define BLOCK_MAX_SECTORS 128
#define BLOCK_NAME_MAX    16

/* Block layer status codes (0 = success, negative = error). */
#define BLOCK_OK        0
#define BLOCK_EINVAL   (-1)
#define BLOCK_EIO      (-2)
#define BLOCK_ETIMEDOUT (-3)
#define BLOCK_ENODEV   (-4)
#define BLOCK_EROFS    (-5)
#define BLOCK_ENOTSUP  (-6)

struct block_device;

typedef int (*block_rw_fn)(struct block_device *dev, uint64_t lba, uint32_t count, void *buffer);
typedef int (*block_flush_fn)(struct block_device *dev);

typedef struct block_device {
    uint32_t id;
    char     name[BLOCK_NAME_MAX];
    uint32_t sector_size;   /* bytes, power of two, >= 512 */
    uint64_t sector_count;
    bool     read_only;
    block_rw_fn read;
    block_rw_fn write;
    block_flush_fn flush;   /* NULL when the backend cannot flush */
    bool     supports_flush;
    uint64_t flush_count;
    bool     last_was_flush;
    void    *private_data;
} block_device_t;

typedef struct {
    block_device_t *dev;
    uint64_t lba;
    uint32_t count;
    void    *buffer;
    bool     write;
    int      status;
} block_request_t;

void            block_init(void);
int             block_register(block_device_t *dev);
uint32_t        block_count(void);
block_device_t *block_get(uint32_t index);

/* Validates a request without touching the device. */
int  block_validate(const block_device_t *dev, uint64_t lba, uint32_t count,
                    const void *buffer, bool write);
int  block_read(block_device_t *dev, uint64_t lba, uint32_t count, void *buffer);
int  block_write(block_device_t *dev, uint64_t lba, uint32_t count, const void *buffer);
int  block_submit(block_request_t *req);
/* Writes back the device's cached data. Returns BLOCK_OK, BLOCK_ENOTSUP when
 * the backend has no flush support, or the backend error (BLOCK_EIO,
 * BLOCK_ETIMEDOUT, BLOCK_ENODEV). */
int  block_flush(block_device_t *dev);
bool block_supports_flush(const block_device_t *dev);
uint64_t block_flushes(void);

const char *block_error_name(int status);
uint64_t    block_requests(void);
uint64_t    block_bytes(void);
uint64_t    block_errors(void);
uint64_t    block_rejected(void);

#ifdef __cplusplus
}
#endif
