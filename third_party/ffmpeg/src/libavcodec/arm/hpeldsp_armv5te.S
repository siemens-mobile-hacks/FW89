/*
 * SPDX-License-Identifier: MIT
 *
 * FW89: the rounding averages of hpeldsp's avg_pixels8 (whole, x2 and y2 half-pel) for
 * ARMv5TE, which has neither ARMv6's UHADD8 nor fast unaligned loads: MPEG-4 B-frames average
 * every predicted block into the forward one. The C code makes four byte loads per unaligned
 * word and an out-of-line rnd_avg32() per word; here the source is read as aligned words and
 * shifted into place (one loop per source alignment), four instructions per rnd_avg32.
 *
 * void ff_avg_pixels8{,_x2,_y2}_armv5te(uint8_t *block, const uint8_t *pixels,
 *                                       ptrdiff_t line_size, int h);
 * block word-aligned, pixels any; the result equals hpeldsp.c's bit for bit.
 */

#include "libavutil/arm/asm.S"

@ \d = rnd_avg32(\a, \b) = (a | b) - (((a ^ b) & 0xFEFEFEFE) >> 1); r12 holds the mask.
.macro  rnd_avg d, a, b
        eor     lr, \a, \b
        orr     \d, \a, \b
        and     lr, lr, r12
        sub     \d, \d, lr, lsr #1
.endm

@ \d = the four bytes from byte \k of the pair \lo, \hi (k 1-3).
.macro  merge d, lo, hi, k
        mov     \d, \lo, lsr #(8 * (\k))
        orr     \d, \d, \hi, lsl #(32 - 8 * (\k))
.endm

@ The averaged row: \s0, \s1 into the block's two words, which take \t0, \t1.
.macro  avg_store s0, s1, t0, t1
        ldr     \t0, [r0]
        ldr     \t1, [r0, #4]
        rnd_avg \t0, \t0, \s0
        rnd_avg \t1, \t1, \s1
        str     \t1, [r0, #4]
        str     \t0, [r0], r2
.endm

.macro  prologue
        push    {r4-r10, lr}
        mov     r12, #0xFE
        orr     r12, r12, r12, lsl #8
        orr     r12, r12, r12, lsl #16
        and     r10, r1, #3
        bic     r1, r1, #3
        add     pc, pc, r10, lsl #2
        nop
.endm

@ One row of eight from byte \k of the aligned words at r1 into \d0, \d1 (registers in
@ ascending order, \t clobbered).
.macro  load_row d0, d1, t, k
  .if \k == 0
        ldmia   r1, {\d0, \d1}
  .else
        ldmia   r1, {\d0, \d1, \t}
        merge   \d0, \d0, \d1, \k
        merge   \d1, \d1, \t, \k
  .endif
        add     r1, r1, r2
.endm

.macro  avg8 k
1:
        load_row r4, r5, r6, \k
        avg_store r4, r5, r7, r8
        subs    r3, r3, #1
        bne     1b
        pop     {r4-r10, pc}
.endm

function ff_avg_pixels8_armv5te, export=1
        prologue
        b       10f
        b       11f
        b       12f
        b       13f
10:     avg8    0
11:     avg8    1
12:     avg8    2
13:     avg8    3
endfunc

@ Bytes \k..\k+8: a = from \k, b = from \k + 1, averaged, then into the block.
.macro  avg8_x2 k
1:
        ldmia   r1, {r4, r5, r6}
        add     r1, r1, r2
  .if \k == 0
        merge   r7, r4, r5, 1
        merge   r8, r5, r6, 1
        rnd_avg r4, r4, r7
        rnd_avg r5, r5, r8
        avg_store r4, r5, r7, r8
  .elseif \k == 3
        merge   r7, r5, r6, 3
        merge   r4, r4, r5, 3
        rnd_avg r4, r4, r5
        rnd_avg r7, r7, r6
        avg_store r4, r7, r5, r6
  .else
        merge   r7, r4, r5, \k
        merge   r8, r5, r6, \k
        merge   r4, r4, r5, \k + 1
        merge   r5, r5, r6, \k + 1
        rnd_avg r4, r4, r7
        rnd_avg r5, r5, r8
        avg_store r4, r5, r7, r8
  .endif
        subs    r3, r3, #1
        bne     1b
        pop     {r4-r10, pc}
.endm

function ff_avg_pixels8_x2_armv5te, export=1
        prologue
        b       10f
        b       11f
        b       12f
        b       13f
10:     avg8_x2 0
11:     avg8_x2 1
12:     avg8_x2 2
13:     avg8_x2 3
endfunc

@ Row n and n + 1 averaged; row n + 1 stays in r4, r5 for the next.
.macro  avg8_y2 k
        load_row r4, r5, r6, \k
1:
        load_row r7, r8, r9, \k
        rnd_avg r6, r4, r7
        rnd_avg r9, r5, r8
        mov     r4, r7
        mov     r5, r8
        avg_store r6, r9, r7, r8
        subs    r3, r3, #1
        bne     1b
        pop     {r4-r10, pc}
.endm

function ff_avg_pixels8_y2_armv5te, export=1
        prologue
        b       10f
        b       11f
        b       12f
        b       13f
10:     avg8_y2 0
11:     avg8_y2 1
12:     avg8_y2 2
13:     avg8_y2 3
endfunc
