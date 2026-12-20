#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Runs the C++ freestanding checks (vtable, templates, constexpr, new/delete).
 * Returns 0 on success or a bitmask of the checks that failed. */
int cpp_selftest(void);

#ifdef __cplusplus
}
#endif
