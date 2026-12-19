# The microphone always delivers digital silence

- Phone(s): el71, s75 (the DSP analog front end is shared)
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the AFE's microphone is fed from QEMU's audio input (qemu 1cc064da65, in
  5b23372175). The stock EL71's sound recorder, with `-audio driver=wav,...,in-path=FILE` and a 1
  kHz tone appended to FILE while it ran, recorded the tone: its playback carried 1 kHz at -34 dBFS
  (the wav backend captures only samples appended after it opens the file; a finished file gives
  silence). Only the boards that include `siemens-sg2-elka.toml` (EL71, E71, S68) and the VS7 have a
  MICROPHONE; the S75 still has none. Filed on /workspace/pmb887x-emu, commit ef7555cf19 (qemu
  96ef1208ad), binary `build-fresh/pmb887x-emu`
- Found by: task S8.1
- Status: partly fixed upstream: EL71, E71 and S68 have a microphone; the S75 doesn't

## What happens

The DSP's analog front end (AFE) model fills the microphone ADC ring with 0 for every sample
while the transmit path is powered (`qemu/hw/arm/pmb887x/dsp/peripheral/afe.c:323-333`,
`afe_transmit_sample`: `data_write(…, 0)`; the file's header comment calls this ring "the
mic-ADC capture buffer"). When it is powered down it replays a fixed 64-word pattern. There is no
way to feed sound in: no QEMU audio input, no file option.

The stock EL71's sound recorder shows it. A 6-second recording, played back with `--wav`,
is exact digital silence: every sample is 0 (−240 dBFS in `audio.py`), while key clicks before
it are captured normally (about −38 dBFS).

## What should happen

The ADC delivers what the microphone hears: at least the electrical noise floor of a real
codec, and preferably host audio (a QEMU audio input or a WAV file), so that a recording or a
call carries a test signal. Evidence for the path: the stock firmware records voice through it
on real phones (sound recorder, calls).

## Minimal reproducer

Stock EL71, no network needed. Key script (save as `tmp/mic.txt`):

```
# Keys pressed before about 35 s are lost or switch the phone off
sleep 40
# Main menu > Extras (*) > Sound recorder (6) > <Record new>
key kp_enter
sleep 2
shot 1-menu
key kp_multiply
sleep 2
key 6
sleep 3
shot 2-recorder
key kp_enter
sleep 2
# Record about 5 s, pause, stop (saves sound000.amr), play it back
key f1
sleep 6
shot 3-recording
key f1
sleep 1
key f2
sleep 3
shot 4-saved
key kp_enter
sleep 9
shot 5-played
```

```sh
python3 tools/emu/emu.py capture mic --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" \
    --gsm off --wav --script tmp/mic.txt --out tmp/mic
python3 tools/emu/audio.py info build/run/mic/audio.wav
```

`5-played.png` shows the media player on sound000.amr (0:06). The capture's last 6 s, the
playback, are all zeros; the key clicks before them are about −38 dBFS. The WAV's time line skips
stretches with no open audio stream.

## Effect on FW89

- **G4 (voice):** the acceptance "a call between two emulators with audio both ways (WAV
  capture)" can't be met. Each side's uplink speech frames encode silence, so the far end hears
  silence (or comfort noise). A WAV capture can show that the downlink speech path runs (the
  decoder output reaches the earpiece), but not that speech crosses the call. Audio in calls
  needs this gap fixed or hardware.
- **v1:** nothing; v1 has no recording.
