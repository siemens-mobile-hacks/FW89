# Bluetooth audio handoff

## What to try on the E71

The Edifier W800BT Plus session in `FW89/tmp/20261228_E71/3/dmesg.old (2).log`
used **SBC at 44.1 kHz**, already at 3,250,000 baud. It spent 27.75 of 35.39 seconds
at bitpool 20. The trace records waits for Bluetooth controller buffers, including 453 ms
of the first 510 ms. It contains no recording and cannot identify the cause of each wait.

The SBC changes are on local `main` through merge `5f0fd7a5b`. The matching E71 debug
update is `/workspace/FW89/tmp/bt-quality-integration/FW89-5f0fd7a5_E71_debug.upd89`.
It includes the SBC changes and predates both the unified firmware and the AAC changes.
Its SHA-256 is `2b70d2cb75f16bd27988eaba39b7e9cfcdb9a1d13909cc002d4aaa18e868034e`.

- **SBC** — `a939acfed` corrects joint stereo scaling. `c13216596` and `370e43e34`
  restore quality when controller credits return and distinguish isolated stalls from
  persistent congestion. The E71 key test also avoids opening the power menu.
  Simulated MP3 playback with GPRS traffic recovered to 295 kbit/s at both UART speeds.
  In two receiver captures the 11–16.5 kHz band on a synthetic multitone was within
  0.5 dB of the input, up from losses of 12.3 and 65.5 dB.
- **AAC** — implemented on `fw89-bt-aac-quality` in `/workspace/FW89-wt/bt-aac-quality`,
  separate from `main`. The last code change is `a1141d703`. Merge `70e12ef07` includes
  the unified firmware base `cda6261d4`. AAC requires a receiver offering AAC.
  It will not change the SBC connection described above.

## What the AAC branch does

- Selects a compatible AAC endpoint and uses the track bitrate instead of counting M4A
  covers or padding. On a flat EQ, compatible tracks can pass through unchanged.
  If the headset declines absolute volume, the phone adjusts AAC-LC stereo gain locally.
  Unsupported frames, in-frame seeks and active EQ can require decoding and re-encoding.
- Bounds variable-rate encoding by the negotiated peak and 651 raw bytes per frame.
  Sustained congestion can reduce that to 315 bytes. Recovery probes continue with a
  maximum five-second interval. Fixed-rate receivers can use up to 224 kbit/s.
- **Audio codecs 1.3** adds the optional `aacenc_limit` export and ARMv5 arithmetic
  fixes. Older packages retain the conservative encoder. Install the matching
  `codecs.pkg89` after the firmware reboots. Automatic selection prefers SBC when
  transcoding would be necessary. Live MP3 to AAC can still use the whole CPU.

See [Bluetooth](doc/bluetooth.md), [audio codecs](doc/audiod-decoders.md) and
[physical controller measurements](doc/hw/bluetooth.md#controller-sleep).

## Verified

- Unified branch lint and 17 scoped host tests passed, including 38 decoder cases.
  The separate app store test passed all 58 cases. The six EL71 emulator cases
  below passed on the earlier build. Repeat them on the unified image.
- On ARM926 software tests, median signal-to-noise improvement against the previous
  128 kbit/s encoder was 5.03 dB at 44.1 kHz and 5.34 dB at 48 kHz across 27 synthetic
  comparisons per rate. These are waveform measurements. Listening tests are still open.
- With the E71 emulator, the padded M4A sample went from nine underruns at 100% CPU
  to zero at about 25% CPU. Original AAC frames matched with absolute volume accepted.
  Local volume, mute, EQ fallback, fixed-rate negotiation and older codecs were exercised.
  A 37-second limit of 70 ACL packets/s ended at 40 s. Full quality returned at 41.9 s.
- A disposable E71 flash copy upgraded from `5f0fd7a5` to the `a1141d70` debug pilot.
  The phone wrote exactly the nine differing blocks, rebooted and installed codecs 1.3.
  The installed image matched the archive. BCORE, EELITE and EEFULL were unchanged.
  A warm reboot skips the cold-start END release, so the package step was run through
  the emulator terminal after the UI started. Playback from this installed copy used
  the new 651-byte ceiling. All 775 packets arrived in order over 18 seconds, with
  zero decoder underruns, dry buffers or decoded breaks. The decoded signal measured
  27.83 dB SNR, compared with 20.39 dB on the same input before the change.

## Remaining checks

1. The builds for E71, S75 and S66 and the separate full check of the merged SBC
   snapshot were still running at handoff. Check their logs first. The full check is
   for `cda6261d4` and does not cover the AAC branch. Avoid starting a duplicate run.
2. Build incrementally from a clean final revision, check the embedded revision and
   flags, rerun the focused cases, then package and verify the unified E71 update
   and matching codec package. Test the actual pair on a disposable copy. The debug
   pilot is a test fixture. No unified AAC update has been cleared for distribution.
3. Repeat the 44.1 kHz 60-packet/s and 48 kHz 76-packet/s runs in isolation.
   Both delivered all packets with zero decoder underruns, but each recorded one dry
   receiver buffer near a host delay. Check timestamps before attributing the cause.
4. Confirm sound on the physical E71 and Edifier with the same source and volume.
   Capture startup codec, bitpool changes and controller waits. Use an AAC-capable
   headset for separate AAC testing. Integrating the AAC branch into current
   `main` and recording any changed image layouts remain open. In particular,
   retest updates after integrating the newer flash programming changes in `fbaba9cce`.

### Focused checks from the AAC worktree

With the project environment, hardware kit and private btvirt socket support loaded,
run these sequentially after the image builds finish.

```sh
scripts/check.sh lint
CHECK_BOARDS=el71 CHECK_TESTS='bluetooth-aac bluetooth-headphones-aac bluetooth-headphones-sbc playback-aac playback-filters-aac playback-filters-sbc' scripts/check.sh build emu
CHECK_BOARDS=s66 CHECK_TESTS='sgold-bluetooth-aac sgold-bluetooth-headphones-aac sgold-bluetooth-headphones-sbc' scripts/check.sh build emu
```

### Evidence and emulator limitations

The workspace retains these local results outside Git.

| Location | Contents |
|---|---|
| `/workspace/FW89-wt/bt-sink-drop/tmp/quality/` | SBC report in `README.md`, interactive `bitrate.html` and receiver comparisons |
| `tmp/unified/encoder.html` and `encoder.csv` | Offline AAC comparison and data in the AAC worktree |
| `tmp/link/`, `tmp/upgrade-pilot/validated.serial` | AAC captures, pressure runs and debug upgrade |
| `tmp/unified-host.log`, `tmp/unified-pkg.log`, `tmp/targeted-f1b6.log` | Host, package and EL71 results |
| `tmp/unified.log`, `tmp/unified-s75.log`, `tmp/unified-sgold.log` | E71, S75 and S66 builds |
| `/workspace/FW89/tmp/bt-quality-integration/full.log` | Full check of the merged SBC snapshot in `/workspace/FW89-wt/bt-ci` |

Commit `0c497876c` documents four limits with reproducers.

- [Headset timing](doc/emu-gaps/2026-12-29-brf6150-acl-clock.md) includes the peer script
  and paired logs. Delaying one completion drained the simulated headset once despite
  delivery of all 2,068 media packets in both runs.
- [BRF6150 radio readings](doc/emu-gaps/2026-12-29-brf6150-radio-queries.md) explains
  the missing controller queries. A value of `-1000` means unavailable.
- [btvirt link policy](doc/emu-gaps/2026-12-29-btvirt-link-policy.md) separates the
  peer's refusals of Role Discovery and Write Link Policy Settings.
- [ARM926 multiply operands](doc/emu-gaps/2026-12-29-armv5-multiply.md) shows why
  emulation alone missed 14 invalid register overlaps. Check the packaged ARM code too.
