/* SPDX-License-Identifier: MIT */
/* The ARM926's data TCM: 8 KB that the CPU reads and writes without waiting and without taking
 * room in the cache. No DMA reaches it. doc/hw/boot-handover.md facts 7 and 9. */
#pragma once

#include <stddef.h>

#define HAL_DTCM_BASE 0x01002000u
#define HAL_DTCM_SIZE 0x2000u

/* Turns the data TCM on at HAL_DTCM_BASE and tests its memory, which loses what it held. NULL if
 * the CPU has none of that size or the test fails. */
void *hal_dtcm_on(void);
