#include "block.h"
#include "string.h"

/*
 * Generic block layer. Drivers register a device with a sector size and a
 * read/write callback; the layer owns request validation and accounting.
 * Drivers stay hardware-specific and never see each other's structures.
 */

static block_device_t *g_devices[BLOCK_MAX_DEVICES];
static uint32_t g_count;
static uint64_t g_requests;
static uint64_t g_bytes;
static uint64_t g_errors;
static uint64_t g_rejected;
static uint64_t g_flushes;

void block_init(void)
{
    memset(g_devices, 0, sizeof(g_devices));
    g_count = 0;
    g_requests = 0;
    g_bytes = 0;
    g_errors = 0;
    g_rejected = 0;
    g_flushes = 0;
}

int block_register(block_device_t *dev)
{
    if (dev == NULL || dev->read == NULL || dev->sector_size < 512 ||
        (dev->sector_size & (dev->sector_size - 1u)) != 0 ||
        dev->sector_count == 0 || g_count >= BLOCK_MAX_DEVICES) {
        return BLOCK_EINVAL;
    }
    dev->id = g_count;
    g_devices[g_count++] = dev;
    return BLOCK_OK;
}

uint32_t block_count(void)
{
    return g_count;
}

block_device_t *block_get(uint32_t index)
{
    return index < g_count ? g_devices[index] : NULL;
}

int block_validate(const block_device_t *dev, uint64_t lba, uint32_t count,
                   const void *buffer, bool write)
{
    if (dev == NULL) {
        return BLOCK_ENODEV;
    }
    if (buffer == NULL || count == 0 || count > BLOCK_MAX_SECTORS) {
        return BLOCK_EINVAL;
    }
    if (write && dev->read_only) {
        return BLOCK_EROFS;
    }
    uint64_t end;
    if (__builtin_add_overflow(lba, (uint64_t)count, &end) || end > dev->sector_count) {
        return BLOCK_EINVAL;
    }
    return BLOCK_OK;
}

static void account(int status, uint32_t count, const block_device_t *dev)
{
    g_requests++;
    if (status == BLOCK_OK) {
        g_bytes += (uint64_t)count * dev->sector_size;
    } else {
        g_errors++;
    }
}

int block_read(block_device_t *dev, uint64_t lba, uint32_t count, void *buffer)
{
    if (dev) {
        dev->last_was_flush = false;
    }
    int status = block_validate(dev, lba, count, buffer, false);
    if (status != BLOCK_OK) {
        g_rejected++;
        return status;
    }
    status = dev->read(dev, lba, count, buffer);
    account(status, count, dev);
    return status;
}

int block_write(block_device_t *dev, uint64_t lba, uint32_t count, const void *buffer)
{
    if (dev != NULL && dev->write == NULL) {
        return BLOCK_EROFS;
    }
    if (dev != NULL) {
        dev->last_was_flush = false;
    }
    int status = block_validate(dev, lba, count, buffer, true);
    if (status != BLOCK_OK) {
        g_rejected++;
        return status;
    }
    status = dev->write(dev, lba, count, (void *)buffer);
    account(status, count, dev);
    return status;
}

int block_submit(block_request_t *req)
{
    if (req == NULL) {
        return BLOCK_EINVAL;
    }
    req->status = req->write ? block_write(req->dev, req->lba, req->count, req->buffer)
                            : block_read(req->dev, req->lba, req->count, req->buffer);
    return req->status;
}

int block_flush(block_device_t *dev)
{
    if (dev == NULL) {
        return BLOCK_ENODEV;
    }
    if (dev->flush == NULL || !dev->supports_flush) {
        return BLOCK_ENOTSUP; /* never pretend a flush succeeded */
    }
    int status = dev->flush(dev);
    if (status == BLOCK_OK) {
        dev->flush_count++;
        dev->last_was_flush = true;
        g_flushes++;
    } else {
        g_errors++;
        dev->last_was_flush = false;
    }
    return status;
}

bool block_supports_flush(const block_device_t *dev)
{
    return dev != NULL && dev->flush != NULL && dev->supports_flush;
}

uint64_t block_flushes(void)
{
    return g_flushes;
}

const char *block_error_name(int status)
{
    switch (status) {
    case BLOCK_OK:        return "ok";
    case BLOCK_EINVAL:    return "invalid request";
    case BLOCK_EIO:       return "device error";
    case BLOCK_ETIMEDOUT: return "timeout";
    case BLOCK_ENODEV:    return "no device";
    case BLOCK_EROFS:     return "read-only";
    case BLOCK_ENOTSUP:   return "operation not supported";
    default:              return "unknown";
    }
}

uint64_t block_requests(void)
{
    return g_requests;
}

uint64_t block_bytes(void)
{
    return g_bytes;
}

uint64_t block_errors(void)
{
    return g_errors;
}

uint64_t block_rejected(void)
{
    return g_rejected;
}
