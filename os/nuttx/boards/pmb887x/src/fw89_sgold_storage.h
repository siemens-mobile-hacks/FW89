/* SPDX-License-Identifier: MIT */
#pragma once

#include <stdbool.h>

/* Storage initialization for full SGOLD boots. Cable boots use volatile drives. */
int fw89_sgold_storage(void);
/* Flash images: keeps every stock-volume access out while on (the crash log's erase, exitflash). */
void fw89_sgold_storage_hold(bool on);
