// SPDX-License-Identifier: MIT
// The same analysis for headset playback of a DSP codec. The synthesis worker (dsp/mp3/core.asm)
// calls it where the equalizer sits otherwise, with the block just copied to D:D6DB and before it
// answers: a0 = parameter sets, four for each 128 stereo samples. The ARM then only reads the
// subbands. It runs from the idle loop, so its length doesn't matter; r6 is never touched.
// SETS holds, for eight blocks of one channel: samples and where to split them to, history from
// and to, and the first of their 200 words. The subbands replace the first 64 (gen.py).
.equ CODE 1E64
.equ OFFSET F400
.equ WINDOW F410
.equ HISTORY F4A0
.equ SETS F530
.equ LEFT F558
.equ Y D558
.equ PCMBUF D6DB
.equ FIRST D380
.equ SPARE D557
segment p {CODE}
block:
	push cfgi
	mov 0x0070 cfgi
	mov 0x{SETS} r5
set:
	mov a0l [0x{LEFT}]
	mov [r5++] r1
	mov [r5++] r4
	bkrep 0x003fu8 0x0000${split_end}
	mov [r1++] a0l
	modr [r1++]
split_end:
	mov a0l [r4++]
	mov [r5++] r1
	mov [r5++] r4
	bkrep 0x0047u8 0x0000${copy_end}
	mov [r1++] a0l
copy_end:
	mov a0l [r4++]
	mov [r5++] r0
	push r5
	mov r0 r3
	bkrep 0x0007u8 0x0000${eight_end}
	mov 0x{OFFSET} r5
	mov 0x{WINDOW} r4
	mov 0x{Y} r2
	bkrep 0x0007u8 0x0000${window_end}
	mov 0x4000 a0
	mpyi y0 +0x0000
	mov r0 a1
	add [r5++] a1
	mov a1l r1
	rep 0x0004u8
	mac [r4++] [r1++s] a0
	mov r0 a1
	add [r5++] a1
	mov a1l r1
	rep 0x0004u8
	mac [r4++] [r1++s] a0
	add p* a0
	shfi a0 a0 -0x000f
window_end:
	mov a0l [r2++]
	// r4 now points at the 8x8 Q13 matrix.
	bkrep 0x0007u8 0x0000${band_end}
	mov 0x{Y} r1
	mov 0x1000 a0
	mpyi y0 +0x0000
	rep 0x0007u8
	mac [r4++] [r1++] a0
	add p* a0
	shfi a0 a0 +0x0003
	lim a0 a0
band_end:
	mov a0h [r3++]
	mov r0 a0
	add 0x0008 a0
eight_end:
	mov a0l r0
	pop r5
	mov [0x{LEFT}] a0
	sub 0x0001 a0
	br 0x0000${set} neq
	pop cfgi
	ret always
block_end:
