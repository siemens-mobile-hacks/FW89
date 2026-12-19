# The S75's WAV capture doesn't follow the loudspeaker gain (PMIC 0x50)

- Phone(s): s75, s68 (the EL71 with the same PMIC model follows it)
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: test/emu/settings_test.py on the S75 with the volume check enabled: -46.5
  dBFS at level 4 against -47.9 at level 9, so the capture still doesn't follow the gain. Filed on
  /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad, bsp e0a5937), binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: task T6.3 (test/emu/settings_test.py)
- Status: open (the cause isn't located)

## What happens

audiod sets the volume mostly with the loudspeaker's PMIC gain, `AMPLIFIER_GAIN_4_5` (0x50 =
0x80 | code, 1.5 dB per code in the model; [../audiod.md](../audiod.md), "Volume"). On the S75 the
capture's level doesn't change with that code. In one run (`--trace-io PMIC`, three
`fw89 audio beep 1` per measurement; the beep is 880 Hz then 1320 Hz, its level set by the key
tones, 2.5 dB per step):

| Volume, key tones | 0x50 during the beeps | 1320 Hz peak (20 ms RMS) |
|---|---|---|
| 9, 8 | 0x91 (code 0x11) | −54.0 dBFS |
| 4, 10 | 0x9D (code 0x1D) | −48.8 dBFS |
| 4, 10, after `mon system_reset` | 0x9D | −52.5 dBFS |
| 9, 8, after `fw89 sys reset` | 0x91 | −54.0, −54.0, −52.4 dBFS |

The code changes by 12 (18 dB quieter), but the level only moves by the key tones' +5 dB. Equal
settings also give levels 2–4 dB apart from one set of beeps to the next. The S75's PMIC writes
at each DSP start are the EL71's except MONO_CONTROL (0x42) = 0x01 (EL71 0x02, both decoded as the
MONO route by `d1094xx.c`), an extra I2S_TX_CONTROL (0x5C) and DAC_CONTROL 0x70 before 0x72. The
bsp wires the S75's loudspeaker to `PMIC:MONO` (`include/siemens-sg2-x75.toml`, `gain = -250`),
like the EL71's, and the S75 has no other speaker without an accessory. The emulator log has no
warning.

On the EL71 the same test gives −31.1 dBFS at volume 9 and key tones 8, −43.0 dBFS at volume 4
and key tones 10, and the same values after a reset
([../hw/dsp-audio-el71.md](../hw/dsp-audio-el71.md) fact 38 measured the gain codes the same way).

## What should happen

`d1094xx_routes_update()` gives every MONO route the gain `1300 − 150 · code` mB, so the capture
should drop by about 18 dB from code 0x11 to 0x1D, as it does on the EL71, and equal settings
should give equal levels.

2026-12-10, S68 (`settings_test.py --board s68`): the same, −53.9 dBFS at volume 9 and key
tones 8 (0x50 = 0x90), −48.7 dBFS at volume 4 and key tones 10 (0x50 = 0x9A), −52.2 dBFS after
`fw89 sys reset`. The S68 writes the EL71's MONO_CONTROL 0x02 and no DAC_CONTROL 0x70 or
I2S_TX_CONTROL, so those S75 differences are not the cause; what the S68 shares with the S75 and
not with the EL71 is the DSP startup stream (personality s75-0801, D69).

## Minimal reproducer

```
FW89_FULLFLASH_S75=/workspace/fullflashes/S75v40lg1.bin \
	python3 test/emu/settings_test.py --board s75
```

Its log prints `confirm beep … dBFS` per measurement; `build/run/settings-s75/trace.log` has the
0x50 writes. By hand on a debug image: `fw89 audio vol 18`, `fw89 audio beep 1`, then
`fw89 audio vol 2`, `fw89 audio beep 1`, and compare the two beeps in the WAV.

## Effect on FW89

The S75's and S68's volume can't be checked in the capture: settings_test.py prints their
levels and doesn't judge them (the EL71 does). The S75's volume curve stays unverified, as in
[../hw/dsp-audio-s75.md](../hw/dsp-audio-s75.md) (D11).
