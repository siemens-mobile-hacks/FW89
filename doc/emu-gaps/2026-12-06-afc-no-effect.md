# The AFC output has no effect on the radio

- Phone(s): el71, s75, e71 (the Bright 6PLA model reads no AFC and no R7 either)
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: AFC still doesn't pull the reference (gsm-air and the RF models unchanged).
  Filed on /workspace/pmb887x-emu, commit ef7555cf19, binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: task S8.2
- Status: open

## What happens

The AFC module (`qemu/hw/arm/pmb887x/afc.c`) stores AFCVAL and ENAFC and nothing else. No other
model reads them: the HD15515x and the GSM air model (`qemu/hw/gsm/`) have no reference-frequency
error. Their only AFC code is in the unrelated BCM2141. The cell's carrier is therefore always
exact. In FW89's gsm-sync test the DSP reports an FCCH frequency offset of 7 (EL71) and −15 (S75)
at AFC 0x4800. These come from the emulated noise, not from the AFC value.

Since 2026-12-19 this also hides FW89's AFC move after a found FCCH that is too far off
(doc/hw/gsm-l1-rf-bright6pla.md facts 29–31): the word is 0 or within ±15, never beyond 0x167, so
the move never runs in the emulator. A user's E71 reads about −990 on every try, an EL71 about
410 on one channel; only hardware checks the move (that doc's "Hardware test").

Since D137 (2026-12-19) FW89 runs the stock's AFC loop in the search and while camped
(doc/hw/gsm-l1-rf.md facts 36–45). With the AFC having no effect the loop is open: whatever
mean the block words have is integrated without end. The stock EL71v45 (ARFCN 30, 180 s) takes
words of −2 to 1 and its AFCVAL wanders between 0x4DB8 and 0x4DCB around its start 0x4DB6. FW89
(EL71 debug, the same cell) takes words of −7 to −1, mostly −3 to −5 (its channel-0 words 0x88 and
0x89 read 15 to 25 and −16 to −8 where the stock's read −1 and 1: FW89's bursts sit differently in
the DSP's window, gsm-l1-rf.md fact 45), so its AFCVAL runs down: 0x4DB6 at the camp, 0x4D24 at
52 s, 0x4C20 at 103 s, then to the curve's end. Nothing in the tests depends on it; the loop's
convergence can't be seen here. The host test `test_l1_afc` checks it on a model of the carrier
and only hardware on a real one (gsm-l1-rf.md, "Hardware test").

## What should happen

On a phone the 26 MHz VCXO is pulled by the AFC's pulse-number-modulation output. The stock
firmware writes AFCVAL with ENAFC from its calibration (EELITE 306, learned value in EEFULL 5437)
and corrects it after each FCCH (doc/hw/gsm-l1-rf.md facts 4 and 15). A wrong AFC value shifts every
carrier by the VCXO's error times the carrier frequency. The FCCH result's frequency word follows
that error.

## Minimal reproducer

```sh
FW89_FULLFLASH_EL71=/workspace/es89/EL71v45.bin test/emu/gsm-sync/run.py --board el71
```

Change `AFC_START` in `test/emu/gsm-sync/gsm_sync.c` to 0x0000 (the far end of the range): the
FCCH frequency result stays as small as at 0x4800 (15 against 7, which is run-to-run noise), and the
SCH still decodes at the first attempt.

## Effect on FW89

FW89's AFC loop (FCCH offset → AFCVAL through the calibration curve) cannot be tested in the
emulator. The gsm-sync test leaves the AFC at the start-up value and does not apply the measured
offset.
