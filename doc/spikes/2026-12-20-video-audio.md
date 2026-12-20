# EL71 playback after a minute

## Phone observations

The owner reported continuous stuttering after an initially smooth start
with `--preset msvideo1`. The supplied handset log from December 20 has
two useful 320 × 240, 25 fps MS Video 1 runs with mono 32 kHz AAC.

| Duration | UI fps | Decoded | Dropped | Skipped | Max lateness |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 39.32 s | 13.84 | 979 | 343 | 0 | 284 ms |
| 60.91 s | 12.31 | 1,343 | 490 | 1 | 340 ms |

In the second run, the player processed about 53.8 seconds of nominal
video in 60.91 seconds. The CPU stayed at 208 MHz. There was no logged
SD retry or DSP restart during that run. The log gives averages and
does not show when audio ran short. The old `decode_ms=0` for this
combination meant the engine did not time the decoder.

The H.263+ 240 × 320 runs ranged from 3.33 to 9.61 UI fps. The first
included AAC synthesis timeouts and a DSP restart. MP3 synthesis also
timed out after a reboot. The cause of those failures is unresolved.
The original H.264 file with stereo 48 kHz AAC showed zero UI frames
during the measured segments. All these observations predate the fixes.

## Reproduction

Use the usual EL71 debug setup with memory timing and DSP audio.
The synthetic test uses a continuous 440 Hz tone. At 61 seconds it
adds noise to a moving pattern. This raises the video rate from about
120 kB/s to 1.2 MB/s while leaving the codec and frame rate unchanged.
The owner's file was unavailable, so this tests one mechanism consistent
with the symptoms.

```sh
python3 test/emu/video_bench.py --board el71 --name video-h264-ms-audio \
  --no-build --full --clips ms-audio.mkv --timeout 320
```

The two encoder payloads match the tested clip. Inspect the end reason
in the serial summary, the audio capture, and both the DSP and audiod
underrun counters. The benchmark also accepts a user-initiated stop.

| EL71 emulator dd0ab6e4fe | Result | UI fps | DSP PCM underruns | Captured tone span |
| --- | --- | ---: | ---: | ---: |
| 59d3d550 | Stuck at 61.16 s, stopped manually | — | 14,971 | 60.84 s |
| Revised buffering and recovery | End at 75.96 s | 20.21 | 0 | 76.00 s |
| Final build | End at 75.96 s | 20.16 | 0 | 76.00 s |

In the original run the reported position and shown count stayed at
61,160 ms and 1,524 while PCM underruns rose from 9,333 to 14,929.
Both completed runs had one 20 ms window below the tone threshold. An
audio feed error `-5` on track 1 appeared at open, before the first
picture, on both old and revised builds. The final run delivered 1,531
UI frames, dropping 157 decoded pictures and skipping 194 packets.
These rates average the entire clip, including the easy first minute.
The earlier 81-second moving crop without the jump in data rate played
through even on the old build.

For a handset comparison, encode a source with the following settings.
This avoids AAC synthesis while keeping the same full-screen H.263+
picture layout. The PCM output still depends on the DSP.

```sh
python3 tools/video/convert.py --preset el71-hq --fps 10 --audio ima input.mp4 HQ10-IMA.mkv
```

On the 81-second synthetic source the EL71 emulator displayed all 809
measured pictures at 10.01 fps and 54% CPU busy with zero reported
underruns and no quiet 20 ms windows. The handset rate remains unverified.

## Why the player stalled

At 48 kbit/s, 8 KiB is about 1.36 seconds of AAC. At 1.2 MB/s the
1.5 MiB video queue holds only about 1.31 seconds of interleaved
pictures. When audiod requested more input, the buffered reader kept
waiting for the full 8 KiB even with complete frames on hand. The
video worker could be waiting for the sound clock to advance before
releasing more video queue space. Neither side could make progress.

The reader now asks for all available space but waits only for the bytes
the decoder needs. Exact reads elsewhere retain their existing behavior.
At startup, if video fills its queue before 16 KiB of sound arrives,
three AAC access units framed by the player suffice for the format
probe. On a dense host test audio had started by picture two, down from
1.32 s of silent pictures followed by a freeze.

At 74 ms of simulated decode delay on a 12 s clip with a rate jump at
3 s, host underruns fell from 134 (1.328 s) to zero. The reader change
alone showed 48 frames. Adding clock recovery for Microsoft Video 1
with frequent keys showed 66. A separate forced 1.65 s stall exceeded
the available audio reserve and still cost about 0.31 s of sound.
Resuming inter pictures at the first timely key raised the number shown
from 120 to 258 in that comparison.

Keep the overlay off during a timing run. On device, compare the new
`audio_underruns` field in `video timing` with any DSP errors and the
adjacent `video summary`. The field samples the audio service's output
ring while the track is active. It cannot identify DSP timeouts or
confirm the cause of the earlier handset stutter by itself.
