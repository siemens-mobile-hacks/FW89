/* SPDX-License-Identifier: MIT */
/* The memory card's block driver (fw89_card.c). */
#pragma once

#define FW89_CARD_DEV "/dev/mmcsd0"

/* Sets up platform/sd and registers FW89_CARD_DEV; called from board_late_initialize. */
int fw89_card_initialize(void);
