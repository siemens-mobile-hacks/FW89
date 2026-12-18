// SPDX-License-Identifier: MIT
// The idle-loop hook (doc/hw/dsp-boot.md): a branch to the worker over the last two words of the
// start code, which runs once, and a call to it over the first nop of the idle loop. The driver
// writes the branch first and the call last, each only over the expected stock words.
.include "layout.inc"

segment p {HOOK}
	br 0x0000${WORKER} always
	callr 0xfffd always
