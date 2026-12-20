#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * User pointer handling. A pointer is accepted only when the whole range is
 * inside the user window AND every page is actually mapped with U/S = 1 in
 * the address space that is active right now (and writable when required).
 * Being inside the window is never sufficient.
 */
bool user_range_valid(uint64_t ptr, uint64_t len, bool write);
bool copy_from_user(void *dst, uint64_t src, size_t len);
bool copy_to_user(uint64_t dst, const void *src, size_t len);

#ifdef __cplusplus
}
#endif
