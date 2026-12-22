; SPDX-License-Identifier: MIT
; FW89 wireless digital gain, Q14. The Volume selector is the UI level
; 0..20. No analog gain, amplifier, PCM player or mixer commands.
.format 2, 22, 1, 4
.version 1
.hwid 0, 0
.mask_rom 0x0801
.scal 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0
.extra 0
.entry open, gain
.entry close, mute
.entry add, gain
.entry remove, mute
.entry volume, gain
.entry msg1642, 0

mute:
	.node Indep
	.case
		DSetVol 0, 0, 0, 0
gain:
	.node Volume
	.case
		DSetVol 0x0000, 0, 0, 0
	.case
		DSetVol 0x00CE, 0, 0, 1
	.case
		DSetVol 0x0104, 0, 0, 2
	.case
		DSetVol 0x0147, 0, 0, 3
	.case
		DSetVol 0x019C, 0, 0, 4
	.case
		DSetVol 0x0206, 0, 0, 5
	.case
		DSetVol 0x028C, 0, 0, 6
	.case
		DSetVol 0x0335, 0, 0, 7
	.case
		DSetVol 0x040A, 0, 0, 8
	.case
		DSetVol 0x0515, 0, 0, 9
	.case
		DSetVol 0x0666, 0, 0, 10
	.case
		DSetVol 0x080F, 0, 0, 11
	.case
		DSetVol 0x0A25, 0, 0, 12
	.case
		DSetVol 0x0CC5, 0, 0, 13
	.case
		DSetVol 0x1013, 0, 0, 14
	.case
		DSetVol 0x143D, 0, 0, 15
	.case
		DSetVol 0x197B, 0, 0, 16
	.case
		DSetVol 0x2013, 0, 0, 17
	.case
		DSetVol 0x2862, 0, 0, 18
	.case
		DSetVol 0x32D6, 0, 0, 19
	.case
		DSetVol 0x4000, 0, 0, 20
