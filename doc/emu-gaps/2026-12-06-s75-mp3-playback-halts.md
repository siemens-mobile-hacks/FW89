# S75: stock MP3 playback halts the firmware

- Phones: s75
- Status: open, cause unknown (a missing model is suspected); not rerun on 631b8405c5

## What happens

Starting an MP3 file from the card's `Music/` in the stock S75v40 Media player stops the firmware:

- With a 22.05 kHz mono MP3 the ARM sends the full DSP set-up (DSET_SCAL, DCONF_LIB, DCONF_PCMA, the
  JTAB graph, DCONF_2S, DSET_VOL), the DSP acknowledges all of it, and nothing more follows.
  DSET_MIC_MODE and the PCMA start never come.
- With an 8 kHz MP3 it stops before any DSP command.

In both cases the last traced accesses are PMIC tone/key-click writes and CGU_CON2 0x2000E073 →
0x2100E073. After that the CPU stays in system mode with IRQ and FIQ masked (PSR 0x800001DF),
looping at A01CC22C–A01CC248: it reads the STM through the veneer at A03EBB1C and calls A01CBFDC
about every 112 ms. The loop was entered through A01CC664. The screen freezes on the player list.
There is no exception, no unknown-module access and no `unimp` message, so the firmware entered this
state by its own logic, probably on a device state that reads differently from the hardware.

WAV files (22.05 kHz mono, 44.1 kHz stereo) and AMR voice memos play correctly on the S75 through
the same DSP and PMIC path, and the EL71 plays all the same MP3 files.

## What should happen

The stock S75 plays MP3 files from the card on real phones.

## Minimal reproducer

```sh
mkdir -p tmp/r/card/Music && cp "$FW89_FULLFLASH_S75" tmp/r/ff.bin
# any 22.05 kHz mono MP3 as tmp/r/card/Music/t22m.mp3
pmb887x-emu --device siemens-s75 --fullflash tmp/r/ff.bin \
  --headless --sdcard "$PWD/tmp/r/card" --gsm-off --trace-io DSP,CGU,SCU,PMIC --trace-time \
  --qemu-monitor unix:tmp/r/mon.sock,server=on,wait=off
```

Through the monitor (`sendkey`), after about 50 s: F2 (My stuff), down, down, Enter (memory card),
right, Enter (Music), select the MP3, Enter. `info registers` then shows R15 in A01CC22C–A01CC248 or
the STM veneer (A03EBB1C → 0x0008E044), with R14 = A01CC23C.

## Effect on FW89

FW89 doesn't use the stock player. The stock S75's MP3 path can't be traced past the DSP set-up; the
S75's PCM sequence comes from WAV playback ([../hw/dsp-audio-s75.md](../hw/dsp-audio-s75.md)).
