# How much ARM time does playback leave for other apps?

Use an EL71 or S75 debug build with `dsp-bench`. Every comparison uses
normal playback at the source rate. First check for underruns, a short
play or audible defects. Then compare how many JPEG pictures the phone
can decode each second alongside the sound. For video, check displayed
frames as well. A faster offline decoder alone does not establish that
another app can do more work.

## On the handset

1. Copy the supplied test card's `Audio/dsp` and `Videos/dsp` folders
   to the same locations on the memory card. Include `Videos/dsp/work.jpg`.
   The media takes about 7 MB. Keep another 1 MB free for reports. To
   generate the files on a PC with FFmpeg and libmp3lame, run
   `python3 tools/dsp_profile_media.py --out tmp/card`. This refuses to
   replace existing fixtures unless invoked with `--force`.
2. Use normal audio settings. Remove any `audio.dsp_decoders` override
   for the test boot. Leave the slider open, stop other playback and
   wait for the SIM, network and media scan to settle. Choose a comfortable
   low volume before starting. The 997 Hz test tone repeats. Keep the
   output device, volume, CPU cap, power source and radio conditions
   fixed for a comparison. Avoid calls and key presses during a run.
3. In Terminal enter `dsp-bench quick`. On the serial console use
   `fw89 dsp-bench quick`. No PC is needed during playback. The first
   seconds are quiet. The video opens in the ordinary player. Wait for
   all five video plays to finish. Return to Terminal and look for
   `dsp-bench: done /card/dsp001.txt rc=0`. Every run uses a new number.
   The last line in the file must be `done rc=0`. This confirms that
   the suite finished. Check the individual measurements separately.
4. Run `dsp-bench all` for the full comparison. The shorter commands
   below can be run separately. Let the phone finish writing, then
   copy the numbered text files from the root of the card. Keep the
   raw files, including failures. Note the model, speaker or headset,
   power source, network conditions and any audible glitches or picture
   defects, with the approximate time. A second full run after reboot
   is useful if results are close.
5. On the PC run `python3 tools/dsp_profile_report.py dsp001.txt dsp002.txt`.
   The analyzer accepts multiple reports and keeps different phones
   and sessions separate. A positive gain favors the right-hand mode.
   A nonzero exit status flags an invalid, incomplete or failed comparison.

| Command | Cases | Approximate duration |
|---|---:|---:|
| `dsp-bench quick` | 12 | 1½ minutes |
| `dsp-bench audio` | 38 | 2–3 minutes |
| `dsp-bench video` | 38 | 8 minutes |
| `dsp-bench all` | 74 | 10–12 minutes |

There is no automatic startup or persistent setting change. A missing
fixture or playback failure stops the suite. Earlier cases are flushed
between plays. A partial file can still be inspected manually.

## What is being compared?

All four videos share one MPEG-4 Part 2 stream at 320 × 240, 25 fps.
The audio files contain three seconds of tone and the videos twelve.
`a16` and `m16` are mono AAC and MP3 at 16 kHz. `a44` and `m44` are
stereo at 44.1 kHz. The PCM output device always uses the DSP.

| Workload | Control | Candidate | What changes |
|---|---|---|---|
| Audio files | auto | dsp | Allow the partial AAC or MP3 transform backend. Both use the same interpolation policy. |
| 16 kHz video | arm | auto | ARM versus automatic DSP FIR interpolation. Both decode audio on ARM. |
| 44.1 kHz video | auto | dsp | Allow DSP transforms at the native output rate. |

The live paths can refill on ARM. The MP3 DSP backend handles synthesis,
and the live AAC path can offload pre-rotation. A positive work count
confirms the corresponding operations ran. It does not mean the entire
codec ran on the DSP. The `fallback` fields count driver refusals.
A decoder may also choose ARM before calling the driver.

Two idle cases measure background CPU use and the JPEG worker alone.
For each clip, normal playback runs in control, candidate, candidate,
control order. That order repeats with the JPEG worker. Quick uses a
single pair per load for a16. The final candidate run collects detailed
DSP timing with the JPEG worker stopped. These trace runs are excluded
from throughput comparisons. On audio traces a separate offline decode
also compares ARM and DSP PCM SHA-256 and records the amount of DSP work.
A checksum match cannot detect glitches introduced later in the output
path. Listen to playback or capture the analog output to check those.

## Interpreting offline PCM hashes

For AAC both backends should produce identical PCM. MP3 synthesis has
a known rounding difference. For the supplied card, the analyzer accepts
the exact pair of SHA-256 digests from the ARM926 PacketVideo decoder and
the independent DSP integer model. It labels this `verified-mp3-rounding`.
On m16, 7,359 of 48,000 samples were one unit lower in signed 16-bit PCM.
On m44 it was 40,426 of 264,600 samples. All other samples matched.
The raw report preserves `equal=0`. A different encoder build can generate
different files. A new mismatched pair is excluded until verified.

To reproduce these references, build the model with the `prepare()`
function in `test/emu/mp3_dsp_test.py`, then run the following from FW89
with the generated files under `tmp/card`.

```sh
PYTHONPATH=test/emu python3 -c 'import mp3_dsp_test as m; m.prepare()'
for clip in m16 m44; do
    for backend in pvmp3 mp3-dsp; do
        qemu-arm -cpu arm926 build/mp3-model/pcmdec.elf -M 0 -b "$backend" \
            -o "tmp/$clip.$backend.pcm" "tmp/card/Audio/dsp/$clip.mp3"
        sha256sum "tmp/$clip.$backend.pcm"
    done
done
```

## Reading a report

- `cpu` gives wall, idle and busy microseconds for the whole phone and
  the running clock at each endpoint. For normal playback compare busy
  milliseconds per second. Busy time includes interrupts, scheduling,
  decoding and other tasks. The endpoints cannot rule out a clock change
  in the middle.
- `pictures` counts completed 160 × 120 JPEG decodes through the Pictures
  app's `fw89_picture_open_mem` API at priority 1. The source stays in
  RAM. The worker has no window and does not compete for SD card reads.
  It uses runnable ARM time so total CPU utilization with it enabled
  is expected to be high. Compare pictures/s and the percentage of its
  standalone rate. This measures the decoder workload, excluding UI
  composition. It cannot predict every game's performance.
- `pcm` records hardware underruns, audio service starvation, reserve,
  output frames, decoder and output time, and maximum cache wait. Some
  silence blocks are normal during startup or drain. Check `video ui`
  for frames actually presented. Compare late and skipped frames as
  well as audio continuity before treating extra JPEG throughput as a win.
- `dsp-prof` separates thread submissions, interrupt chains, missed
  chains, retries, acknowledgement spins, timeouts and errors. Commands
  55, 56, 57, 58 and 59 are MP3 window, AAC rotation, FIR, AAC FFT and
  MP3 DCT. Short setup transfers such as 32 can poll.
- `dsp-time` and `dsp-max` give totals and maxima in elapsed microseconds.
  Lock and slot time are within preparation. The semaphore includes time
  spent in other threads. Resume starts at the last IRQ2. Spin is time
  in acknowledgement checks when polling occurred. TX and RX measure
  shared-memory staging. These intervals can overlap and include
  preemption. Do not sum them into CPU consumption. See the
  [command timing investigation](video-audio-dsp.md#does-the-arm-spin-while-a-codec-command-runs).

## Emulator check

With the board's fullflash variable set, run
`python3 test/emu/dsp_bench_test.py --board el71 --no-build` after
building debug firmware. Substitute `s75` for S75. The default quick
check reads the actual card report and checks recorded tones for duration
and gaps. Use `--suite audio`, `video` or `all` for the longer experiments.
Memory timing is enabled. These checks validate the experiment. Physical
measurements still require the corresponding handset.
