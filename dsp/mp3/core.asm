// SPDX-License-Identifier: MIT
// Resident part of FW89's MP3 synthesis. The stock idle loop calls `worker` (hook.asm) each time
// it wakes, with interrupts enabled. A job waits when PENDING holds MAGIC; the worker runs it,
// counts it in DONE and raises INT_TOMCU2. Interrupt handlers save what they use and don't
// save r6 (doc/hw/dsp-boot.md), so this code never touches r6.
.include "layout.inc"

segment p {WORKER}
worker:
	mov [0x{PENDING}] a0
	cmp 0x{MAGIC} a0
	brr {run} eq
	ret always
run:
	push cfgi
	push cfgj
	push sv
	call 0x0000${SYNTH} always
	pop sv
	pop cfgj
	pop cfgi
	clr a0 always
	mov a0l [0x{PENDING}]
	mov [0x{DONE}] a0
	add 0x0001 a0
	mov a0l [0x{DONE}]
	mov 0x0004 a0l
	mov a0l [0x{TOMCU}]
	ret always
worker_end:
