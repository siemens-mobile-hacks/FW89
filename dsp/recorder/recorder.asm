// SPDX-License-Identifier: MIT
// FW89's PCM recorder for mask ROM 0602, which has none (doc/hw/sgold-s66-dsp.md, "FW89's PCM
// recorder"). It hangs on the ROM's own hook of the voice memo's dispatcher (P:5A2A), called once
// per uplink frame (case 0), before the stock's patch there, whose address the ARM puts in at STOCK + 1.
// It answers VM_CMD's mode 0010, a bit the ROM doesn't look at: each frame goes
// into the next of three places in the shared memory, then the count, COM flag 14 and interrupt 3.
.equ CODE 0F00
.equ HOOK 5888
.equ MODE 5D94
.equ FRAME 2A48
.equ COUNT DA2D
.equ PLACE DA2E
.equ SLOTS DA2F
.equ END DC0F
.equ COM_SET E691
.equ TOMCU E610
segment p {CODE}
record:
	cmpv 0x0000 a1l
	brr {frame} eq
STOCK:
	call 0x0000${NONE} always
NONE:
	ret always
frame:
	call 0x0000${STOCK} always
	mov [0x{MODE}] a0
	tst0 0x0010 a0l
	ret eq
	mov [0x{PLACE}] a0
	mov a0l r1
	mov 0x{FRAME} r0
	mov 0x00a0 r4
word:
	mov [r0++] a0l
	mov a0l [r1++]
	modr [r4--]
	brr {word} nr
	mov r1 a0
	cmpv 0x{END} a0l
	brr {next} neq
	mov 0x{SLOTS} a0
next:
	mov a0l [0x{PLACE}]
	mov [0x{COUNT}] a0
	inc a0 always
	mov a0l [0x{COUNT}]
	mov 0x4000 a0l
	mov a0l [0x{COM_SET}]
	mov 0x0008 a0l
	mov a0l [0x{TOMCU}]
	ret always
record_end:
