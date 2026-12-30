/* SPDX-License-Identifier: MIT */
#pragma once

#include <platform/accessory.h>
#include <audiod/service.h>

static enum audiod_headset wired_headset(void *ctx) {
	(void)ctx;
	switch (accessory_headset()) {
		case ACCESSORY_HEADSET_IN:
			return AUDIOD_HEADSET_IN;
		case ACCESSORY_HEADSET_PRESSED:
			return AUDIOD_HEADSET_PRESSED;
		default:
			return AUDIOD_HEADSET_GONE;
	}
}
