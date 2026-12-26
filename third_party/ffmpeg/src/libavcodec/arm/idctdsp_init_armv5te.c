/*
 * Copyright (c) 2009 Mans Rullgard <mans@mansr.com>
 *
 * This file is part of FFmpeg.
 *
 * FFmpeg is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * FFmpeg is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with FFmpeg; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

#include <stdint.h>

#include "libavutil/attributes.h"
#include "libavutil/intreadwrite.h"
#include "libavcodec/avcodec.h"
#include "libavcodec/idctdsp.h"
#include "idct.h"
#include "idctdsp_arm.h"

/* FW89: match idct_col's W4 and rounding for a DC-only column. */
static inline int col_dc(int row)
{
    return (row + 32) * 16383 >> 20;
}

enum { AXIS_FULL, AXIS_DC, AXIS_COL, AXIS_ROW };

/* FW89: the ARM926 takes a line into its cache on a read only. After it the
 * eight rows' stores stay in the cache instead of going to the SDRAM one by one. */
static av_always_inline void fetch_rows(const uint8_t *dst, ptrdiff_t stride)
{
    for (int i = 0; i < 8; i++, dst += stride)
        *(const volatile uint8_t *)dst;
}

static void put_block(uint8_t *dst, ptrdiff_t stride, int16_t *block)
{
    fetch_rows(dst, stride);
    if (!(((uintptr_t)dst | (uintptr_t)block | stride) & 3)) {
        int axis = ff_simple_idct_axis_armv5te(block);
        if (axis == AXIS_ROW) {
            for (int x = 0; x < 8; x++)
                dst[x] = av_clip_uint8(col_dc(block[x]));
            uint32_t left = AV_RN32A(dst), right = AV_RN32A(dst + 4);
            for (int i = 1; i < 8; i++) {
                AV_WN32A(dst + i * stride, left);
                AV_WN32A(dst + i * stride + 4, right);
            }
            return;
        }
        if (axis != AXIS_FULL) {
            int dc = col_dc((int16_t)(block[0] * 8));
            for (int i = 0; i < 8; i++, dst += stride) {
                int value = axis == AXIS_DC ? dc : block[8 * i];
                uint32_t fill = av_clip_uint8(value) * 0x01010101U;
                AV_WN32A(dst, fill);
                AV_WN32A(dst + 4, fill);
            }
            return;
        }
    }
    ff_simple_idct_put_armv5te(dst, stride, block);
}

// FW89: one-dimensional transforms have the same bounds as the full
// columns. Reuse the assembly ramp for the sum with a prediction byte.
extern const uint8_t ff_simple_idct_clip_armv5te[4351];

static void add_block(uint8_t *dst, ptrdiff_t stride, int16_t *block)
{
    const uint8_t *clip = ff_simple_idct_clip_armv5te + 2048;
    int axis = ff_simple_idct_axis_armv5te(block);
    if (axis == AXIS_ROW) {
        for (int x = 0; x < 8; x++) {
            int value = col_dc(block[x]);
            for (int y = 0; y < 8; y++)
                dst[y * stride + x] = clip[dst[y * stride + x] + value];
        }
        return;
    }
    if (axis != AXIS_FULL) {
        int dc = col_dc((int16_t)(block[0] * 8));
        for (int i = 0; i < 8; i++, dst += stride) {
            int value = axis == AXIS_DC ? dc : block[8 * i];
            if (value)
                for (int x = 0; x < 8; x++)
                    dst[x] = clip[dst[x] + value];
        }
        return;
    }
    ff_simple_idct_add_armv5te(dst, stride, block);
}

av_cold void ff_idctdsp_init_armv5te(IDCTDSPContext *c, AVCodecContext *avctx,
                                     unsigned high_bit_depth)
{
    if (!avctx->lowres && !high_bit_depth &&
        (avctx->idct_algo == FF_IDCT_AUTO ||
         avctx->idct_algo == FF_IDCT_SIMPLEAUTO ||
         avctx->idct_algo == FF_IDCT_SIMPLEARMV5TE)) {
        c->idct_put  = put_block;
        c->idct_add  = add_block;
        c->idct      = ff_simple_idct_armv5te;
        c->perm_type = FF_IDCT_PERM_NONE;
    }
}
