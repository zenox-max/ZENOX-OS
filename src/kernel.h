#pragma once
#include "bootinfo.h"

/* Read-only view of the handoff information captured by the UEFI boot phase. */
const boot_info_t *kernel_boot_info(void);

/* Spawns /SHELL.ELF as a ring-3 process and waits for it, returning to the
 * kernel shell afterwards. Falls back to the kernel shell on any failure. */
void kernel_launch_user_shell(void);
