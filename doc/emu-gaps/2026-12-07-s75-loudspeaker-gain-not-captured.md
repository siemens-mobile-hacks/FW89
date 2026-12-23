# The S75's WAV capture doesn't follow the loudspeaker gain (PMIC 0x50)

- Phones: s75 (the EL71 and S68 with the same PMIC model follow it)
- Status: open, reproduced on 631b8405c5; cause not located

## What happens

audiod sets the volume mostly with the loudspeaker's PMIC gain AMPLIFIER_GAIN_4_5 (0x50 = 0x80 |
code, 1.5 dB per code in the model; [../audiod.md](../audiod.md), "Volume"). On the S75 the
capture's level doesn't change with that code. `settings_test.py` measures three `fw89 audio beep 1`
each time (1320 Hz peak, 20 ms RMS, dBFS):

| Volume, key tones | S75 | S68 | EL71 |
|---|---|---|---|
| 9, 8 | −47.9 | −27.7 | −25.0 |
| 4, 10 | −46.5 | −43.2 | −37.0 |
| 4, 10, after a restart | −46.5 | −43.2 | −37.0 |
| 9, 8, after `fw89 sys reset` | −47.9 | −27.7 | −25.1 |

In an earlier trace of the S75, 0x50 was 0x91 (code 0x11) at volume 9 and 0x9D (code 0x1D) at
volume 4: 12 codes, 18 dB quieter, against key tones 5 dB louder. The S75's level rises by 1.4 dB
instead, and at volume 9 it is about 20 dB below the other two phones.

The S75's PMIC writes at a DSP start differ from the EL71's in MONO_CONTROL (0x42) = 0x01 (EL71
0x02, both decoded as the MONO route), an extra I2S_TX_CONTROL (0x5C) and DAC_CONTROL 0x70 before
0x72. The S68 writes the EL71's values.

## What should happen

`d1094xx_routes_update()` gives every MONO route the gain `1300 − 150 · code` mB, so the capture
should drop by about 18 dB from code 0x11 to 0x1D, as on the EL71.

## Minimal reproducer

```
FW89_FULLFLASH_S75=<S75v40 fullflash> python3 test/emu/settings_test.py --board s75
```

Its log prints `confirm beep … dBFS` per measurement; the instance's `trace.log`
(`build/run/settings-s75/`) has the 0x50 writes. By hand on a debug image: `fw89 audio vol 18`,
`fw89 audio beep 1`, then `fw89 audio vol 2`, `fw89 audio beep 1`, and compare the two beeps in the
WAV.

## Effect on FW89

`settings_test.py` prints the S75's and the S68's levels and judges only the EL71's. The S75's volume
curve stays unverified ([../hw/dsp-audio-s75.md](../hw/dsp-audio-s75.md)).
