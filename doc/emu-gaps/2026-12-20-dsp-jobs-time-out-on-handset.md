# FW89's own DSP programs time out on the EL71 handset, not in the emulator

- Phones: el71
- Status: open; the cause isn't known and may be FW89's rather than the emulator's

## What happens

On the owner's EL71 (debug images, GSM switched off, charger connected) the first command of FW89's
own DSP code can time out: MP3 or AAC synthesis as DSP jobs, or the FIR interpolation
([../video-audio-dsp.md](../video-audio-dsp.md)). The log shows

- `dsp: MP3 synthesis off after error -110` within 20 ms of the first music track, or
  `dsp: AAC synthesis off after error -110` and `dsp: FIR disabled after error -110` when an MP4's
  AAC soundtrack starts;
- then `dsp: hung (timeouts): 3 unanswered in a row, last command 41 on pipe 1 (flag not cleared)`
  (or command 25 on pipe 2), `audio: routing request failed (-110)` and
  `dsp: restarted after hang (timeouts)`;
- after the restart, the same again with the next AAC frame or FIR call.

One log holds 55 AAC synthesis timeouts and 55 DSP restarts; 52 of them ended with command 33 on
pipe 0 waiting for its flag to clear, which is the last unanswered command, not necessarily the one
that caused the hang. The stock's own DSP code answers in the same boots: the DSP boot, the voice
memo recorder and the PCM player. An ADPCM AVI that played without a DSP error was silent; its 8 kHz
sound goes through the FIR, so a FIR that answers wrongly could explain that (not shown).

In the emulator the same images, recordings and sequence play with the sound in the WAV, and no
command times out.

## What should happen

The same behaviour on both. Either the emulator's TeakLite runs something the phone's doesn't
(timing, a memory or interrupt difference), or FW89's DSP code depends on something only the
emulator provides.

## Minimal reproducer

1. On the phone, boot an EL71 debug image with the default DSP decoders (`audiod: dsp decoders`
   lists `aac-dsp`).
2. Capture `fw89 dsp-info`, play MS Video 1 or H.263 with 32 kHz mono AAC for at least 30 s, capture
   `fw89 dsp-info` again, and compare synthesis errors, command timeouts and restarts with the
   playback log.
3. As a control set `audio.dsp_decoders = 0` in `/card/fw89-test.cfg`, restart and play the same
   file. That disables FW89's DSP codecs and FIR and keeps PCM output on the DSP. Remove the
   override afterwards.

## Effect on FW89

audiod starts the output again after a DSP restart, and after repeated failures a codec stays on the
ARM until the next start (`dsp: AAC on ARM until reboot`; [../mp3-dsp.md](../mp3-dsp.md)). The
emulator tests `video-sound` and `video-sound-gsm` check recovery from an injected hang only. Zero
underruns in the output ring don't show a stalled PCM consumer.
