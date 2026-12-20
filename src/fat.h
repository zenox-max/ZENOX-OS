#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Registers the read-only FAT filesystem with the VFS ("fat"). */
int fat_register(void);

#ifdef __cplusplus
}
#endif
