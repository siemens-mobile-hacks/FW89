/* SPDX-License-Identifier: MIT */
/* The SGOLD's sleep routine (sccu_sgold.c), for sccu.c alone. */
#pragma once

#include <stdint.h>

/* Flags beside FLAG_STICK: the stock's order (none: A) and its second variant. */
#define SGOLD_SLEEP_STICK   2u
#define SGOLD_SLEEP_ORDER_B 4u
#define SGOLD_SLEEP_ORDER_C 8u
#define SGOLD_SLEEP_SECOND  16u

/* Never called where it is linked: the copy in the ITCM is. Returns END_* of sccu_steps.h. */
extern const uint32_t sgold_sleep_routine[], sgold_sleep_routine_end[];
typedef uint32_t (*sgold_sleep_fn)(uint32_t frames, uint32_t flags);
