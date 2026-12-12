/* SPDX-License-Identifier: MIT */
/*
 * RGB565 rectangle copies and fills by the PL080 (hal/dma.h; spike prototype "dma2d",
 * doc/spikes/S-display-path.md). Blocking: the calling thread sleeps while the DMA runs, so other
 * threads get the CPU. Any thread; calls are serialised. Cache maintenance is done here.
 * Strides are in pixels. Returns 0 or a negative errno (then nothing was written: the caller
 * copies by CPU).
 */
#pragma once

#include <stdint.h>

int blit_init(void);
int blit_copy16(uint16_t *dst, int dst_stride, const uint16_t *src, int src_stride, int w, int h);
int blit_fill16(uint16_t *dst, int dst_stride, uint16_t color, int w, int h);
