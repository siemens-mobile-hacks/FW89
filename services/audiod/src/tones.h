/* SPDX-License-Identifier: MIT */
#pragma once

#include "player.h"

/* The ops of the phone's outputs (struct player_out_ops): tone, tone_active and stock_tone. */
int tones_play(void *ctx, const struct player_tone *tone);
bool tones_active(void *ctx);
int tones_stock(unsigned int number, const uint8_t **data, size_t *size);
