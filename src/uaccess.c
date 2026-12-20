#include "uaccess.h"
#include "paging.h"
#include "memory.h"
#include "io.h"
#include "string.h"

static uint64_t current_root(void)
{
    return read_cr3() & PTE_ADDR_MASK;
}

bool user_range_valid(uint64_t ptr, uint64_t len, bool write)
{
    if (len == 0) {
        return true;
    }
    if (ptr < PAGING_USER_BASE || len > PAGING_USER_WINDOW) {
        return false;
    }
    uint64_t end = ptr + len;
    if (end < ptr || end > PAGING_USER_BASE + PAGING_USER_WINDOW) {
        return false;
    }

    const uint64_t root = current_root();
    for (uint64_t page = ptr & ~(uint64_t)(PAGE_SIZE - 1u); page < end; page += PAGE_SIZE) {
        page_flags_t f;
        if (!paging_query_in(root, page, &f) || !f.present || !f.user) {
            return false;
        }
        if (write && !f.write) {
            return false;
        }
    }
    return true;
}

bool copy_from_user(void *dst, uint64_t src, size_t len)
{
    uint8_t *out = (uint8_t *)dst;
    while (len > 0) {
        if (!user_range_valid(src, 1, false)) {
            return false;
        }
        size_t chunk = PAGE_SIZE - (size_t)(src & (PAGE_SIZE - 1u));
        if (chunk > len) {
            chunk = len;
        }
        if (!user_range_valid(src, chunk, false)) {
            return false;
        }
        memcpy(out, (const void *)(uintptr_t)src, chunk);
        out += chunk;
        src += chunk;
        len -= chunk;
    }
    return true;
}

bool copy_to_user(uint64_t dst, const void *src, size_t len)
{
    const uint8_t *in = (const uint8_t *)src;
    while (len > 0) {
        if (!user_range_valid(dst, 1, true)) {
            return false;
        }
        size_t chunk = PAGE_SIZE - (size_t)(dst & (PAGE_SIZE - 1u));
        if (chunk > len) {
            chunk = len;
        }
        if (!user_range_valid(dst, chunk, true)) {
            return false;
        }
        memcpy((void *)(uintptr_t)dst, in, chunk);
        in += chunk;
        dst += chunk;
        len -= chunk;
    }
    return true;
}
