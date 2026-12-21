# FW89's own DSP programs time out on the EL71 handset, not in the emulator

- Phone(s): el71
- Emulator: /workspace/pmb887x-emu-latest, commit dd0ab6e4fe, binary build/
- Found by: task fw89-video-sound (the owner, 2026-12-20: "Videos now play without sound",
  "Generally there is no sound in the music too")
- Status: open; the cause is not known, and it may be FW89's rather than the emulator's

## What happens

On the owner's EL71 (debug images 6beda903 and f1e97b12, GSM switched off, charger connected),
the first command of FW89's own DSP code times out. That code is MP3 or AAC synthesis as DSP jobs
(D108, D122) or the FIR interpolation (doc/video-audio-dsp.md). The handset's system log shows:

- `dsp: MP3 synthesis off after error -110` within 20 ms of the first music track, or
  `dsp: AAC synthesis off after error -110` and `dsp: FIR disabled after error -110` when an
  MP4's AAC soundtrack starts;
- then `dsp: hung (timeouts): 3 unanswered in a row, last command 41 on pipe 1 (flag not
  cleared)` (or command 25 on pipe 2), `audio: routing request failed (-110)` at a script word,
  and `dsp: restarted after hang (timeouts)`;
- after the restart, the next AAC frame and FIR call time out again.

The stock's own DSP code answers on the same boots: the DSP boot, the voice memo recorder used
for the Camera's recordings (the files have their sound), and the PCM player (an ADPCM AVI played
6 s with no DSP error and no underrun). The owner still heard nothing from that AVI. Its 8 kHz
sound goes through the FIR once 200 ms are buffered, so a FIR that returns without answering
correctly could explain that silence too. This is not shown.

In the emulator the same images, the same recordings and the same sequence (GSM off from boot, a
pulsed charger faked with `fw89 powerd fake-charger charger`) play with the sound in the WAV,
and none of these commands time out.

## What should happen

The stock's DSP commands and FW89's jobs should behave the same on both. Either the emulator's
TeakLite runs something the handset's doesn't (timing, a memory or interrupt difference), or FW89's
DSP code depends on something only the emulator provides.

## Minimal reproducer

1. Boot an EL71 debug image with the default DSP decoders enabled. Confirm
   that the startup line `audiod: dsp decoders` lists `aac-dsp`.
2. Capture `fw89 dsp-info`, play MS Video 1 or H.263 with 32 kHz mono AAC
   for at least 30 seconds, then capture `fw89 dsp-info` again. Compare
   synthesis errors, command timeouts and restarts with the playback log.
   In the December 21 log, 52 of 55 hangs ended with command 33 on pipe 0
   waiting for its flag to clear. That identifies the last unanswered
   command, not necessarily the one that caused the hang.
3. For a control, set `audio.dsp_decoders = 0` in `/card/fw89-test.cfg`,
   reboot and replay the same file. This disables FW89's DSP codecs and FIR
   while keeping PCM output on the DSP. Remove the override after testing.

On firmware `35ad8768`, both EL71 emulator tests passed with
`CHECK_BOARDS=el71 CHECK_TESTS="video-sound video-sound-gsm" scripts/check.sh build emu`.
These tests play AVI and MP4 fixtures and deliberately inject a DSP hang.
Both captured the test tone after recovery. The injected hang tests
recovery only. Neither run reproduced the spontaneous AAC timeout.

## Effect on FW89

After a DSP restart during route setup, audiod retries output startup
(`services/audiod/src/out_dsp.c`). Commit `35ad8768` also limits repeated
synthesis retries for each codec. The original handset timeout remains open.

## 2026-12-21 EL71 playback

The owner's debug log (`tmp/20261221/dmesg.log`) contains 55 AAC synthesis
timeouts and 55 DSP restarts. During the 128 × 96 MS Video 1 run from
uptime 27.64 to 64.60 s there were 25 restarts. At 10 fps the 129 frames
shown represent 12.9 seconds of video in 36.87 seconds of playback.
No frames were dropped or skipped. The player follows the sound position,
and the output ring's zero underruns cannot detect a stalled PCM consumer.
The 320 × 240 run at uptime 66.75 to 79.09 s had eight restarts and
6.34 UI fps at a nominal 25 fps. Both H.263 runs also had restarts,
and dropped 43 and 63 pictures respectively. Their final smoothed decode
times of 56 and 35 ms leave little or no room in a 40 ms frame period.

The D123 recovery loop cleared the failed synthesis flag on every DSP
restart. The host DSP test now injects repeated timeouts and checks
that a second failure keeps the affected codec on the ARM across
further DSP restarts. The cause of the first timeout is still open.
On the handset, replay the same clips in one boot and check for
`dsp: AAC on ARM until reboot`, any subsequent restarts, audible gaps
and the ratio of UI fps to source fps. The emulator can check normal
playback but does not reproduce the original timeout.
