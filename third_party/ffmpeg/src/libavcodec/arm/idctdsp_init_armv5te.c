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
#include "libavcodec/avcodec.h"
#include "libavcodec/idctdsp.h"
#include "idct.h"
#include "idctdsp_arm.h"

#include "libavutil/intreadwrite.h"

/* Reject textured blocks cheaply, then verify every remaining coefficient.
 * Restrict the word fill to aligned rows, as ARM926 traps unaligned accesses. */
static void put_block(uint8_t *dst, ptrdiff_t stride, int16_t *block)
{
    if (!(((uintptr_t)dst | (uintptr_t)block | stride) & 3) &&
        !(block[1] | AV_RN32A(block + 2) | AV_RN32A(block + 8))) {
        uint32_t ac = 0;
        for (int i = 4; i < 64; i += 4)
            ac |= AV_RN32A(block + i) | AV_RN32A(block + i + 2);
        if (!ac) {
            /* Match the 16-bit result of row_dc_only, then idct_col's W4 and rounding. */
            int row = (int16_t)(block[0] * 8);
            uint32_t fill = av_clip_uint8((row + 32) * 16383 >> 20) * 0x01010101U;
            for (int i = 0; i < 8; i++, dst += stride) {
                AV_WN32A(dst, fill);
                AV_WN32A(dst + 4, fill);
            }
            return;
        }
    }
    ff_simple_idct_put_armv5te(dst, stride, block);
}

av_cold void ff_idctdsp_init_armv5te(IDCTDSPContext *c, AVCodecContext *avctx,
                                     unsigned high_bit_depth)
{
    if (!avctx->lowres && !high_bit_depth &&
        (avctx->idct_algo == FF_IDCT_AUTO ||
         avctx->idct_algo == FF_IDCT_SIMPLEAUTO ||
         avctx->idct_algo == FF_IDCT_SIMPLEARMV5TE)) {
        c->idct_put  = put_block;
        c->idct_add  = ff_simple_idct_add_armv5te;
        c->idct      = ff_simple_idct_armv5te;
        c->perm_type = FF_IDCT_PERM_NONE;
    }
}
