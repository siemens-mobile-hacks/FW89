# The AFC output has no effect on the radio

- Phones: all (HD155153NP, HD155165BP, Bright 6PLA and PMB627x models)
- Status: open, seen in the source of 631b8405c5

## What happens

The AFC module (`qemu/hw/ifx/afc/afc.c`) stores AFCVAL and ENAFC and nothing else reads them: the RF
models and the air model (`qemu/hw/gsm/`) have no reference-frequency error, and the Bright 6PLA
model ignores R7 too. Every carrier is exact. The DSP's FCCH frequency word stays within ±15 (EL71
7, S75 −15 at AFC 0x4800), which is the emulated noise.

## What should happen

On a phone the AFC's pulse-number-modulated output pulls the 26 MHz VCXO. The stock writes AFCVAL
with ENAFC from its calibration (EELITE 306, learned value in EEFULL 5437) and corrects it after
each FCCH ([../hw/gsm-l1-rf.md](../hw/gsm-l1-rf.md) facts 4 and 15). A wrong value shifts every
carrier by the VCXO's error times the carrier frequency, and the FCCH frequency word follows it.

## Minimal reproducer

```sh
FW89_FULLFLASH_EL71=<EL71v45 fullflash> third_party/siegsm/test/emu/gsm-sync/run.py --board el71
```

Change `AFC_START` in that folder's `gsm_sync.c` to 0x0000, the far end of the range: the frequency
result stays as small and the SCH still decodes at the first attempt.

## Effect on FW89

- The AFC loop (gsm-l1-rf.md facts 36–45) runs open: it integrates whatever mean the block words
  have. The stock EL71v45 (ARFCN 30, 180 s) takes words of −2 to 1 and its AFCVAL wanders between
  0x4DB8 and 0x4DCB around its start 0x4DB6. FW89 takes −7 to −1 on the same cell, so its AFCVAL
  runs down (0x4DB6 at the camp, 0x4D24 at 52 s, 0x4C20 at 103 s) to the end of the curve. No test
  depends on it. The loop is checked by the host test `test_l1_afc` against a model of the carrier.
- The AFC move after an FCCH that is too far off
  ([../hw/gsm-l1-rf-bright6pla.md](../hw/gsm-l1-rf-bright6pla.md) facts 29–31) never runs: the word
  never passes 0x167. A user's E71 reads about −990 on every try, an EL71 about 410 on one channel.
- Convergence can be checked only on a phone (gsm-l1-rf.md, "Hardware test").
