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

#include <stdint.h>
#include <string.h>

#include "config.h"
#include "libavutil/attributes.h"
#include "blockdsp.h"

static void clear_block_c(int16_t *block)
{
    memset(block, 0, sizeof(int16_t) * 64);
}

static void clear_blocks_c(int16_t *blocks)
{
#if FW89_LAVC_8BIT && HAVE_ARMV5TE && !defined(__thumb__)
    /* Eight stores of four zero words clear one 8x8 coefficient block.
     * The caller provides six contiguous blocks. Keep the generic path
     * for pointers that lack the word alignment required by STMIA. */
    if (!((uintptr_t)blocks & 3)) {
        unsigned n = 6;
        __asm__ volatile(
            "mov r1, #0\n\t"
            "mov r2, #0\n\t"
            "mov r3, #0\n\t"
            "mov ip, #0\n\t"
            "1:\n\t"
            ".rept 8\n\t"
            "stmia %0!, {r1, r2, r3, ip}\n\t"
            ".endr\n\t"
            "subs %1, %1, #1\n\t"
            "bne 1b"
            : "+r"(blocks), "+r"(n)
            :
            : "r1", "r2", "r3", "ip", "cc", "memory");
        return;
    }
#endif
    memset(blocks, 0, sizeof(int16_t) * 6 * 64);
}

static void fill_block16_c(uint8_t *block, uint8_t value, ptrdiff_t line_size,
                           int h)
{
    int i;

    for (i = 0; i < h; i++) {
        memset(block, value, 16);
        block += line_size;
    }
}

static void fill_block8_c(uint8_t *block, uint8_t value, ptrdiff_t line_size,
                          int h)
{
    int i;

    for (i = 0; i < h; i++) {
        memset(block, value, 8);
        block += line_size;
    }
}

av_cold void ff_blockdsp_init(BlockDSPContext *c)
{
    c->clear_block  = clear_block_c;
    c->clear_blocks = clear_blocks_c;

    c->fill_block_tab[0] = fill_block16_c;
    c->fill_block_tab[1] = fill_block8_c;

#if ARCH_ARM
    ff_blockdsp_init_arm(c);
#elif ARCH_PPC
    ff_blockdsp_init_ppc(c);
#elif ARCH_RISCV
    ff_blockdsp_init_riscv(c);
#elif ARCH_X86 && HAVE_X86ASM
    ff_blockdsp_init_x86(c);
#elif ARCH_MIPS
    ff_blockdsp_init_mips(c);
#endif
}
