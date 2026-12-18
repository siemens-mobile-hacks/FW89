/*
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

#ifndef AVCODEC_XVIDIDCT_H
#define AVCODEC_XVIDIDCT_H

#include <stdint.h>

#include "idctdsp.h"

void ff_xvid_idct(int16_t *const in);

void ff_xvid_idct_init(IDCTDSPContext *c);

void ff_xvid_idct_init_x86(IDCTDSPContext *c);
void ff_xvid_idct_init_mips(IDCTDSPContext *c);
/* FW89: ARMv5TE, the same results as ff_xvid_idct with the clamped put and add. */
void ff_xvid_idct_put_armv5te(uint8_t *dest, ptrdiff_t line_size, int16_t *block);
void ff_xvid_idct_add_armv5te(uint8_t *dest, ptrdiff_t line_size, int16_t *block);

#endif /* AVCODEC_XVIDIDCT_H */
