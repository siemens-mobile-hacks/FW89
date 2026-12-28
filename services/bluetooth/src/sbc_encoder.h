/* SPDX-License-Identifier: MIT */
#pragma once

#include <sbc.h>

struct bt_sbc {
	sbc_t arm;
	int16_t history[144];
	bool dsp;
	unsigned cookie;
	unsigned offloaded, fallback;
};

int bt_sbc_encode(struct bt_sbc *s, const int16_t *pcm, const struct sbc_frame *frame,
                  uint8_t *out, unsigned size);

/* A frame of eight bands as mono at half its rate, 4 samples a block: all that a phone hears that
 * plays mono at 16 kHz, for a third of the time. 0, or -1 for a broken frame. Not mixed with
 * sbc_decode() on one S without sbc_reset(). */
int bt_sbc_decode_half(
        sbc_t *s, const uint8_t *data, unsigned size, struct sbc_frame *frame, int16_t *pcm);

int bt_sbc_pack(int16_t *samples, const struct sbc_frame *frame, uint8_t *out, unsigned size);
