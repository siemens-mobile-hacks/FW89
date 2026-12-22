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

int bt_sbc_pack(int16_t *samples, const struct sbc_frame *frame, uint8_t *out, unsigned size);
