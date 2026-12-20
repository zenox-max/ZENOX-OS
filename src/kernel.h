#pragma once
#include "bootinfo.h"

/* Read-only view of the handoff information captured by the UEFI boot phase. */
const boot_info_t *kernel_boot_info(void);
