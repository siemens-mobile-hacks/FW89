# S75: stock MP3 playback halts the firmware

- Phone(s): s75
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: not rerun; the flash timing changed since (qemu fb1127b5eb, 14f21eeb55), so
  can't tell without a run. Filed on /workspace/pmb887x-emu, commit ef7555cf19, binary
  `build-fresh/pmb887x-emu`
- Found by: task S0.2
- Status: open (cause unknown, suspected missing model)

## What happens

Starting an MP3 file in the stock S75 Media player (S75v40, card file in `Music/`) stops the
firmware:
- With a 22.05 kHz mono MP3, the ARM sends the full DSP set-up (DSET_SCAL, DCONF_LIB,
  DCONF_PCMA, the JTAB graph, DCONF_2S, DSET_VOL), the DSP acknowledges all of it, and then the
  ARM sends nothing more. DSET_MIC_MODE and the PCMA start never come.
- With an 8 kHz MP3 it stops before any DSP command.

In both cases:
- The last traced accesses are PMIC tone/key-click writes and CGU_CON2 0x2000E073 → 0x2100E073.
- After that the CPU stays in system mode with IRQ and FIQ masked (PSR 0x800001DF), looping in the
  firmware at A01CC22C–A01CC248. The loop reads the STM through the veneer at A03EBB1C and calls
  A01CBFDC about every 112 ms. It was entered through A01CC664 (return address A01CC668 on the
  stack at 0x82FF0).
- The VM stays "running" and the screen freezes on the player list.

A run with `--trace 'UNKNOWN,DSP.UNKNOWN' --qemu-stop-on-exception --qemu-debug guest_errors,unimp`
logged no exception, no unknown-module access and no `unimp` message after the key press. So the
firmware entered this state on purpose, by its own logic, probably on a device state it reads
differently from the hardware.

In the same session, WAV files (22.05 kHz mono, 44.1 kHz stereo) and AMR voice memos play
correctly on the S75 through the same DSP and PMIC path. The EL71 plays all the same MP3 files.

## What should happen

The stock S75 plays MP3 files from the card on real phones: the S75v40 firmware ships the MP3
player that shows them, and it is the phone's advertised feature. The EL71 in the same emulator
plays the same files.

## Minimal reproducer

```sh
mkdir -p tmp/r/card/Music && cp "$FW89_FULLFLASH_S75" tmp/r/ff.bin
# any 22.05 kHz mono MP3 as tmp/r/card/Music/t22m.mp3
/workspace/pmb887x-emu/build-fresh/pmb887x-emu --device siemens-s75 --fullflash tmp/r/ff.bin \
  --headless --sdcard "$PWD/tmp/r/card" --gsm-off --trace-io DSP,CGU,SCU,PMIC --trace-time \
  --qemu-monitor unix:tmp/r/mon.sock,server=on,wait=off
```

Through the monitor (`sendkey`): after about 50 s, F2 (My stuff), down, down, Enter (memory
card), right, Enter (Music), select the MP3, Enter. Then `info registers` shows R15 in
A01CC22C–A01CC248 or the STM veneer (A03EBB1C → 0x0008E044), with R14 = A01CC23C. The trace ends
at the CGU_CON2 write above.

Logs of the task's runs were in the S0.2 worktree's `tmp/run/s75-t1.log` (22.05 kHz MP3) and
`tmp/run/s75-t2.log` (AMR, then 8 kHz MP3). They are scratch files and are not kept.

## Effect on FW89

- The stock S75's MP3 path can't be traced past the DSP set-up. S0.2 got the S75 PCM sequence
  from WAV playback instead ([../hw/dsp-audio-s75.md](../hw/dsp-audio-s75.md)), so nothing in S0.2
  is blocked.
- FW89 itself doesn't use the stock player. The gap only matters for later comparisons with the
  stock S75's MP3 behaviour (for example its buffer handling at 44.1 kHz).
