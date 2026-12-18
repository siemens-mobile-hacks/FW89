/*
 * SPDX-License-Identifier: MIT
 * FW89: the Xvid IDCT (xvididct.c) with its put and add, for ARMv5TE.
 * Every result equals the C code's, including its 32-bit wraparound
 * and its 16-bit row stores.
 */

#include "libavutil/arm/asm.S"

#define TAN1   0x32EC
#define TAN2   0x6A0A
#define TAN3   0xAB0E
#define SQRT2  0x5A82

.macro  pack lo, hi
        .word   ((\lo) & 0xffff) | (((\hi) & 0xffff) << 16)
.endm

@ Sixty-four bytes a row: c4, the rounding, then halfword pairs for SMULxy.
.macro  row_coefs c1, c2, c3, c4, c5, c6, c7, rnd
        .word   \c4, \rnd
        pack    \c2, \c6
        pack    \c6, -(\c2)
        pack    \c1, \c3
        pack    \c5, \c7
        pack    \c3, -(\c7)
        pack    -(\c1), -(\c5)
        pack    \c5, -(\c1)
        pack    \c7, \c3
        pack    \c7, -(\c5)
        pack    \c3, -(\c1)
        .word   0, 0, 0, 0
.endm

#define TAB04 22725, 21407, 19266, 16384, 12873,  8867, 4520
#define TAB17 31521, 29692, 26722, 22725, 17855, 12299, 6270
#define TAB26 29692, 27969, 25172, 21407, 16819, 11585, 5906
#define TAB35 26722, 25172, 22654, 19266, 15137, 10426, 5315

@ Aligned so that the pointer's low byte marks the end of rows 0-3 and
@ bit 8 tells them from rows 4-7.
        .text
        .balign 512
xvid_rows:
        row_coefs TAB04, 65536
        row_coefs TAB17, 3597
        row_coefs TAB26, 2260
        row_coefs TAB35, 1203
        row_coefs TAB04, 0
        row_coefs TAB35, 120
        row_coefs TAB26, 512
        row_coefs TAB17, 512

@ r0 = row, r1 = its coefficients; returns at the end of a group of four rows.
.macro  rows_pass
1:      ldrd    r2,  r3,  [r0]
        ldrd    r4,  r5,  [r0, #8]
        orr     r12, r3,  r4
        orr     r12, r12, r5
        orrs    r12, r12, r2,  lsr #16
        bne     3f
        ldmia   r1,  {r10, r11}
        add     r1,  r1,  #64
        smlabb  r12, r2,  r10, r11
        movs    r12, r12, asr #11
        beq     2f                      @ xvididct.c leaves such a row as it is
        mov     r12, r12, lsl #16
        orr     r10, r12, r12, lsr #16
        mov     r11, r10
        strd    r10, r11, [r0]
        strd    r10, r11, [r0, #8]
2:      add     r0,  r0,  #16
        tst     r1,  #0xff
        bne     1b
        b       4f
3:      ldmia   r1!, {r10, r11}
        smlabb  r12, r2,  r10, r11
        smulbb  lr,  r4,  r10
        ldmia   r1!, {r10, r11}
        add     r6,  r12, lr
        sub     r7,  r12, lr
        smulbb  r12, r3,  r10
        smlabt  r12, r5,  r10, r12
        smulbb  lr,  r3,  r11
        smlabt  lr,  r5,  r11, lr
        sub     r9,  r6,  r12
        add     r6,  r6,  r12
        sub     r8,  r7,  lr
        add     r7,  r7,  lr
        ldmia   r1!, {r10, r11}
        smultb  r12, r2,  r10
        smlatt  r12, r3,  r10, r12
        smlatb  r12, r4,  r11, r12
        smlatt  r12, r5,  r11, r12
        ldmia   r1!, {r10, r11}
        smultb  lr,  r2,  r10
        smlatt  lr,  r3,  r10, lr
        smlatb  lr,  r4,  r11, lr
        smlatt  lr,  r5,  r11, lr
        add     r10, r6,  r12
        sub     r6,  r6,  r12
        add     r11, r7,  lr
        sub     r7,  r7,  lr
        mov     r10, r10, asr #11
        mov     r6,  r6,  asr #11
        mov     r11, r11, asr #11
        mov     r7,  r7,  asr #11
        strh    r10, [r0]
        strh    r11, [r0, #2]
        strh    r7,  [r0, #12]
        strh    r6,  [r0, #14]
        ldmia   r1!, {r10, r11}
        smultb  r12, r2,  r10
        smlatt  r12, r3,  r10, r12
        smlatb  r12, r4,  r11, r12
        smlatt  r12, r5,  r11, r12
        ldmia   r1!, {r10, r11}
        smultb  lr,  r2,  r10
        smlatt  lr,  r3,  r10, lr
        smlatb  lr,  r4,  r11, lr
        smlatt  lr,  r5,  r11, lr
        add     r10, r8,  r12
        sub     r8,  r8,  r12
        add     r11, r9,  lr
        sub     r9,  r9,  lr
        mov     r10, r10, asr #11
        mov     r8,  r8,  asr #11
        mov     r11, r11, asr #11
        mov     r9,  r9,  asr #11
        strh    r10, [r0, #4]
        strh    r11, [r0, #6]
        strh    r9,  [r0, #8]
        strh    r8,  [r0, #10]
        add     r1,  r1,  #16
        add     r0,  r0,  #16
        tst     r1,  #0xff
        bne     1b
4:
.endm

@ One pixel from the column value in \r: r0 walks down the column, r5 is free.
.macro  pixel r, add
.if \add
        ldrb    r5,  [r0]
        add     \r,  r5,  \r,  asr #6
.else
        mov     \r,  \r,  asr #6
.endif
        cmp     \r,  #255
        mvnhi   \r,  \r,  asr #31
        strb    \r,  [r0], r1
.endm

@ The columns' butterflies from s (r10), t (r11), d (r12), u (lr), mm7 (r8),
@ mm4 (r9), mm6 (r6) and mm5 (r7), then the pixels and the next column.
@ r2 = coefficient column, r3 = TAN1 | TAN2 << 16, r4 = TAN3 | SQRT2 << 16.
.macro  col_out add, loop
        add     r10, r10, r8
        sub     r8,  r10, r8,  lsl #1
        add     r12, r12, r9
        sub     r9,  r12, r9,  lsl #1
        add     r11, r11, r6,  lsl #1
        sub     r6,  r11, r6,  lsl #2
        add     lr,  lr,  r7,  lsl #1
        sub     r7,  lr,  r7,  lsl #2
        pixel   r10, \add
        pixel   r11, \add
        pixel   lr,  \add
        pixel   r12, \add
        pixel   r9,  \add
        pixel   r7,  \add
        pixel   r6,  \add
        pixel   r8,  \add
        sub     r0,  r0,  r1,  lsl #3
        add     r0,  r0,  #1
        add     r2,  r2,  #2
        ldr     r5,  [sp, #4]
        cmp     r2,  r5
        bne     \loop
.endm

@ The odd half's mm6 and mm5 into r6 and r7 as (SQRT2 * x) >> 16.
.macro  sqrt2_pair
        mov     r5,  r4,  lsr #16
        mul     r10, r6,  r5
        mul     r11, r7,  r5
        mov     r6,  r10, asr #16
        mov     r7,  r11, asr #16
.endm

.macro  xvid_idct name, add
function \name, export=1
        push    {r0, r1, r4-r11, lr}
        add     r12, r2,  #64
        ldmia   r12!, {r3-r10}
        orr     r11, r3,  r4
        orr     r11, r11, r5
        orr     r11, r11, r6
        orr     r11, r11, r7
        orr     r11, r11, r8
        orr     r11, r11, r9
        orr     r11, r11, r10
        ldmia   r12, {r3-r10}
        orr     r11, r11, r3
        orr     r11, r11, r4
        orr     r11, r11, r5
        orr     r11, r11, r6
        orr     r11, r11, r7
        orr     r11, r11, r8
        orr     r11, r11, r9
        orr     r11, r11, r10
        add     r12, r2,  #16
        push    {r11, r12}              @ rows 4-7 coded, the end of the columns
        mov     r0,  r2
        ldr     r1,  =xvid_rows
        rows_pass
        tst     r1,  #0x100
        beq     5f
        ldr     r12, [sp]
        cmp     r12, #0
        bne     1b
5:      ldr     r2,  [sp, #4]
        ldr     r12, [sp]
        sub     r2,  r2,  #16
        ldr     r0,  [sp, #8]
        ldr     r1,  [sp, #12]
        ldr     r3,  =TAN1 | (TAN2 << 16)
        ldr     r4,  =TAN3 | (SQRT2 << 16)
        cmp     r12, #0
        beq     7f
6:      ldrsh   r6,  [r2, #16]
        ldrsh   r7,  [r2, #112]
        ldrsh   r8,  [r2, #48]
        ldrsh   r9,  [r2, #80]
        smulwb  r10, r7,  r3
        smulwb  r11, r6,  r3
        add     r10, r10, r6
        sub     r11, r11, r7
        smulwb  r6,  r9,  r4
        smulwb  r7,  r8,  r4
        add     r6,  r6,  r9
        add     r6,  r6,  r8
        add     r7,  r7,  r8
        sub     r7,  r7,  r9
        add     r8,  r10, r6
        sub     r9,  r11, r7
        sub     r10, r10, r6
        add     r11, r11, r7
        add     r6,  r10, r11
        sub     r7,  r10, r11
        sqrt2_pair
        ldrsh   r10, [r2, #32]
        ldrsh   r11, [r2, #96]
        smulwt  r12, r11, r3
        smulwt  lr,  r10, r3
        add     r12, r12, r10
        sub     lr,  lr,  r11
        ldrsh   r10, [r2]
        ldrsh   r11, [r2, #64]
        add     r10, r10, r11
        sub     r11, r10, r11, lsl #1
        sub     lr,  r11, lr
        rsb     r11, lr,  r11, lsl #1
        sub     r12, r10, r12
        rsb     r10, r12, r10, lsl #1
        col_out \add, 6b
        b       8f
7:      ldrsh   r6,  [r2, #16]
        ldrsh   r8,  [r2, #48]
        smulwb  r11, r6,  r3
        smulwb  r7,  r8,  r4
        add     r7,  r7,  r8
        sub     r10, r6,  r8
        add     r8,  r6,  r8
        sub     r9,  r11, r7
        add     r11, r11, r7
        add     r6,  r10, r11
        sub     r7,  r10, r11
        sqrt2_pair
        ldrsh   r12, [r2, #32]
        ldrsh   r10, [r2]
        smulwt  lr,  r12, r3
        sub     lr,  r10, lr
        rsb     r11, lr,  r10, lsl #1
        sub     r12, r10, r12
        rsb     r10, r12, r10, lsl #1
        col_out \add, 7b
8:      add     sp,  sp,  #16
        pop     {r4-r11, pc}
        .ltorg
endfunc
.endm

xvid_idct ff_xvid_idct_put_armv5te, 0
xvid_idct ff_xvid_idct_add_armv5te, 1
