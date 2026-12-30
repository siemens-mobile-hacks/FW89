/* SPDX-License-Identifier: MIT */
#pragma once

#include "core.h"

int sampler_start(void);
void sampler_want(bool want);
void sampler_period(uint32_t ms);
/* Consume the peak once per charging tick. */
void sampler_read(struct charge_in *in, uint32_t now);
bool sampler_low(int *mv);
bool sampler_early(const struct charge *charge, bool radio);
unsigned sampler_quality(void);

/* Each power service reports the first failure through its own logger. */
void sampler_failed(int error);
