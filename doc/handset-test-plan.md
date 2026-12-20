# FW89 handset tests outside GSM

This checklist accompanies the 2d421490 debug images for EL71, S68 and S75 and the separate experimental S66 installation. The SGOLD2 version reads `2d42149+` because the working tree included concurrent build-tool changes. The addresses and sizes below apply only to this kit. Use one results folder per phone. First collect a normal boot and a short playback session. Save logs before longer tests rotate them.

## 1. Before a write

- [ ] Check the physical model, charged battery, reliable cable and a known independent recovery method. Compare two full reads from this handset and keep its untouched original on a second device. Preserve current files separately. Stop before writing if reads disagree, power is marginal or recovery is uncertain. S68 and S75 lack the EL71 boot service hook.
- [ ] In the kit directory run `sha256sum -c SHA256SUMS`. Open just the matching file in the flasher. Use file offset zero, raw device addresses and the entire file. Confirm the displayed start and length. **Never interrupt the flash at a progress threshold.** Read back and compare before first boot. Outside the ranges below the entire pre-boot flash must match the pre-write dump. See [flash instructions](flasher.md).

| Handset | File | Start | Length | End exclusive |
|---|---|---|---|---|
| EL71 | FW89_EL71_From_0008.bin | 0x00080000 | 0x00880000 (8,912,896 bytes) | 0x00900000 |
| S68 or S75 | FW89_S68_S75_From_0008.bin | 0x00080000 | 0x007C0000 (8,126,464 bytes) | 0x00840000 |
| S66 | Stop here and use section 7 | Two separate ranges | See private README | Never write across the gap |

- [ ] EL71 and S75 only. With the phone off, merge the **contents** of `card/` into a backed-up test card. Avoid overwriting personal files. Allow 70 MiB free. For a small card start with Audio/dsp, Videos/dsp including work.jpg, Videos/25fps.mkv and FW89TEST/S25.mkv. S68 has no slot. Use internal files there and skip the card benchmark. S66 has no working card driver.
- [ ] Record model, boot hash including any +, boot method, battery, charger, clock cap, card model and free space. Use normal clocks. Stop tests on heat, unstable power, spontaneous reset, storage corruption or a recovery prompt. Choose Off if offered. Avoid formatting, repair, battery depletion, forced crashes and clock overrides.

## 2. First ten minutes on each SGOLD2 phone

- [ ] Start unplugged. Photograph the version, verify the detected model, orientation, colors, screen edges and keypad light. On S75 check for a lit panel, correct colors, working sound and no stray flash LED. Record seconds to Home and media scan completion. Repeat a normal cold start without the card on EL71/S75. Check for stale drives, stalls and lost preferences.
- [ ] Test short, held and released keys, softkeys, Back, End, repeat, dim, sleep and wake. On EL71 open and close the slider at Home and during playback. Check lock, wake and accidental presses. Up at Home must leave paused and playing music unchanged.
- [ ] Check the 3×4 menu with arrows and each physical shortcut, including * 0 #. Verify Developer contains Cell monitor, System log and GSM transmit, Other has the additional apps, and empty cells do nothing. Check clipping, icons, Bluetooth and the left network indicator, Russian text, long names, CPU and RAM indicators against `fw89 heap`. Verify no bundled sample track appears on an empty library.
- [ ] In Files move rapidly through a large folder, reverse direction, open the selected item and return. Note missed or queued keys and selection errors. Open a known photo, zoom if available, toggle fullscreen with # and return. On S68 watch for card-only prompts or inaccessible menu items.
- [ ] Play a known WAV, MP3 and AAC at low volume. Check start, channel balance, seek, pause, resume, volume, next, previous, background play, screen sleep and return from video. Repeat a familiar track through a compatible headset, pausing before plugging or removing. Check speaker mute and restore, distortion, pop, hiss and the first silent or clipped second. Save `fw89 dsp-info` before and after failures, including any PW_DOWN refusal. Compare S75 speaker and headset levels separately.

## 3. First priority for EL71 and S75 • real ARM capacity

Allow for the phone's ARM being **2–3× slower** on CPU-heavy work. Use that range to plan headroom. Clock scaling alone cannot predict card reads, display transfers or DSP waits. Measure on the phone. At 25 fps the frame budget is 40 ms. A purely CPU-bound step taking 14 ms in emulation could consume 28–42 ms before other work. Keep the actual playback rate fixed.

- [ ] Let scanning settle. Keep output route, low volume, display, power, radios and clock unchanged. Remove any audio.dsp_decoders override. Leave the slider open. The repeated 997 Hz tone starts after a quiet interval. Avoid input while a suite runs.
- [ ] In Terminal run `dsp-bench quick` (12 cases). On serial prefix each command with `fw89 `. Wait for five videos and the final report. If successful run `dsp-bench all` (74 cases), then **separately** `dsp-bench helix` (50 cases). Allow extra time on hardware. Repeat close results after a cold start with suite order reversed. See [DSP test details](dsp-phone-bench.md) for shorter runs and counters.
- [ ] Save every numbered `/card/dspNNN.txt`, including incomplete ones. Check the last line for `done rc=0`. Run `python3 dsp_profile_report.py dsp*.txt` in the kit with copies from one phone. Note exact case and time of clicks, gaps, stalls or video corruption. If a run stops, capture the last case, available heap, DSP state and logs before retrying.
- [ ] First reject short plays, audible faults, underruns, drift and incorrect pictures. For clean real-time runs compare concurrent JPEG decodes/s against the worker alone, idle percentage, displayed fps, late frames and repeatability. The JPEG task measures useful work another app can get. If the player delivers more frames but JPEG slows, report both. Prefer the path that preserves playback and leaves the most ARM capacity.
- [ ] Compare MP3 and AAC at 16 and 44.1 kHz. Check DSP work, fallback, codec errors and `dsp-prof` submissions, retries, missed chains and spins. Save `dsp-time` and `dsp-max` for staging, semaphore and IRQ-to-resume delays. These times overlap. Never sum them as CPU cost. Separate ARM busy time from elapsed waiting. At 16 kHz the video comparison tests FIR interpolation. At 44.1 kHz it tests partial DSP decoding. MP3 synthesis and AAC pre-rotation are partial offloads. DSP PCM output alone proves neither. Helix compares two ARM decoders. Mark fallback cases separately.

## 4. Video correctness and display cost

- [ ] **S75 first.** Play `Videos/25fps.mkv` from the start twice. This is the exact H.263 regression file. Compare windowed and # fullscreen, then seek back across the first defect and pause. Film the display with a second device. Record first bad timestamp, block positions, trails, color errors, whether they clear at a keyframe and whether audio continues. Compare the same timestamp on PC and EL71. Use S25.mkv as the MJPEG control and the original S75 camera recording video004.3gp if available. Report rotation, seek and sound.
- [ ] **EL71 first.** Run COMPARE/A10, A15 and A25, then B25, C25, M25 and T25. Run STEP25 in increasing size within each L and W series. Compare FW89TEST/P25, L25, W25 and S25. Keep orientation fixed per series. Record exact filename, screen mode, wall duration, sync at start/end, skips and controls. Repeat the slowest and first failing case three times. Include any other previously troublesome local clips by name.
- [ ] For one clean pass let the clip finish untouched. Record serial replies in order below, waiting for the player to finish after open. On a separate pass test pause, scrub both ways, #, volume and Back. Try ending with an empty queue, then starting over paused and playing music. Wait one minute for spurious skipped-file alerts or unexpected resume.

```text
fw89 paging
fw89 dsp-info
fw89 cpu-info reset
fw89 gfx-stats reset
fw89 video open /card/COMPARE/A15.mp4
fw89 gfx-stats
fw89 cpu-info
fw89 dsp-info
fw89 paging
```

- [ ] Run `python3 playback_report.py dmesg.old.log dmesg.log > playback.csv` with available logs oldest first. Compare decoded, published and UI frames, lateness and skips. Keep the display recording even when counters look good.
- [ ] For display diagnosis photograph `fw89 gfx-argb rgb` and `fw89 gfx-argb`, then `fw89 ui-resume`. Expect matching rainbow gradients and white grid. Measure `fw89 ui-bench` and separate ten-second menu, Java and video runs bracketed by graphics stats reset/read. Record `fw89 gfx-proto` defaults. Change one supported switch at a time, reopen the same clip, compare YUV off/on for H.264, direct and area for transfers. Restore defaults between runs. Check BARS.png for tint, tearing, stride and edge errors.

## 5. Storage, Java and long runs

- [ ] **EL71 restored files and S75 MMC.** Log `fw89 card info` and twice run `fw89 card sum /card/FW89TEST/SEEK30.mp4`. Expect 19,201,819 bytes, CRC32 83C717BF. Save transfer rates and retries. Stop on mismatch and compare the card offline. Play once for 30 minutes, tracking drift, heat and heap. On another run hold Right to seek near 29:45 and watch the ending.
- [ ] Check Data, Cache, Config and card only where present. Record read-only, missing, protected and skipped files separately. Compare known JARs such as Wappo2 and SeaBattle to backup by size and hash before blaming Java. Check a deep path, long and Cyrillic names, thumbnails, library scan and an existing playlist. On backed-up writable volumes only, create a uniquely named disposable file, rename it, restart normally, read back and compare. Remove only the test copy. Avoid interrupted writes and disk migration.
- [ ] **Java**. Use the same owned Marble Madness JAR throughout (S75 reference SHA-256 starts `2c59859518e8`). Film three fresh launches and three warm relaunches. Record launch to first progress bar, bar duration and first playable input separately. Keep game data intact. Record the median and spread, build, drive, display scale, sound, heap and paging before and after exit. Compare with a small working 2D title and a heavier 3D title. Try softkeys, directions, sound, vibration, pause, resume, save and reopen. Report any missing class or method with the exact JAR hash.
- [ ] **Parallel app**. Time the same launch and fixed 30-second game route with music off, then a looping MP3 and then AAC. Use identical game sound settings. Check that playback continues throughout. If the game takes audio focus, record that and repeat with game sound disabled. Count missed inputs and audio gaps. Repeat in reverse order. Compare with the JPEG worker for a reproducible second workload.
- [ ] **S75 Jazelle** remains a separate RAM-only diagnostic after stable tests. Keep normal apps on the interpreter. With Java closed, record `fw89 java jazelle status` and `fw89 java jazelle probe` including JIDR, JOSCR and JMCR. Hardware bytecode execution, null-handler offsets 2 and 7 and register restoration still need a supervised diagnostic session. The execution probe can reset the phone. Skip it on these installed images.

## 6. Bluetooth, cable, power and restart on SGOLD2

- [ ] **S68 and S75 controller startup is unverified.** Repeat on EL71 as a control. Settings → Bluetooth → enable. Record time to Ready, name, icon and `bluetooth: controller ready` or first failure step and error. On failure save the log and skip PAN. Toggle power and check whether the UI remains responsive.
- [ ] Enable tethering on your Android device and open its pairing screen. Find it from FW89 and pair with a fresh PIN. Test cancel and retry. Record Android version, PIN prompt type and time to address. Inspect `fw89 net status` for bnep0, route and DNS. Try `fw89 browser fetch http://example.com/` and a browser page. Save HTTP status separately from network setup.
- [ ] Leave the successful connection enabled and do a normal off/on with Android available. Check automatic reconnect, restored address, browser and icon without retyping the PIN. Repeat with tethering initially unavailable, then enable it and try manual retry. Verify explicit disconnect and Bluetooth off clear route, DNS and icon. Check next boot after deliberate disable. Record save errors on read-only storage.
- [ ] On your trusted network test Settings → SSH server over PAN. Follow [PAN and SSH](pan-ssh.md) for the temporary password and PC connection. If Wi-Fi cannot route to PAN, try the supplied Android relay. Record direct versus relayed, verify the host key and run `fw89 heap`. Confirm disconnect or disabling SSH ends access. Stop the relay and tethering. Keep credentials and bond files private.
- [ ] **Cable OBEX**. On EL71/S75, and S68 where available, close the serial terminal first. At 115200 use `sieobex connect /dev/ttyUSB0` with the actual port, then `sieobex status`, `sieobex ls /` and `sieobex ls /Data`. Check MMCard where present. Pull a known file and compare. Optionally round-trip a new test folder on backed-up writable storage. Disconnect and confirm serial output and `fw89 fs ls /data` return. Record device identity, capacity, packet or timeout failures and `fw89 obex last`.
- [ ] **Power**. Record `fw89 power-info` and `fw89 powerd status` at idle, during playback and after rest. Note voltage, temperature, gauge, brightness and low alerts, particularly an early S75 shutdown. Compare `fw89 time` twice a minute apart with a watch and after normal off/on. With healthy battery and cable removed, compare up to two hours asleep to ordinary use. Check wake latency, charge loss and missed keys. End before low battery.
- [ ] **Offline charging regression**. **Skip EL71 and S68 pending the [overvoltage investigation](hw/charging-overvoltage.md).** Only during supervised normal charging with a known-good compatible charger and healthy battery. Log plug detection, charger type, voltage, temperature and state. Select Switch off **with charger still attached**. Time to charging screen without replugging. Note dark screen, full reboot or delayed display. Test wake, unplug and ordinary power-on. Compare plugging into an already-off phone. Record natural charge transitions and full indication if observed. Disconnect for abnormal heat or readings. Never force a threshold or leave charging unattended.
- [ ] **Restart last**. On a stable charged S68 try Restart once, release End, time logo, light, sound and console. If black, record whether one ordinary power-key start works. Do not loop. Record S75 restart only after saving all data. Defer deliberate EL71 restart because of earlier flash LED and crash behavior. Use normal power-off for reconnect tests and log spontaneous restarts.

## 7. S66 only • independent installation and checks

**Neither top-level binary works on S66.** This is experimental, limited to 32 MiB BC65 0200 hardware ID 333. Physical installation and recovery are unqualified. Prefer a known RAM boot for initial keypad checks. If there is no verified recovery method, stop at RAM tests. Keep charger and RS-MMC out. Do not try forced clocks, charging or restart on this port.

- [ ] Read [S66 Flasher](s66-flasher.md) and [S66 layout](s66-installation.md). In the separate S66 directory compare the SHA-256 of a fresh complete stock read with Original in `private/README.txt`. Require two identical reads. If different, **do not use the prepared files**. Save originals and any readbacks privately. Never write a whole emulator dump or the .img.
- [ ] Only after all checks, use `private/install/1-body_From_0084.bin` at raw 0x00840000, file offset zero and length 0x005A0000 (5,898,240 bytes). Confirm the README matches. Read back and compare before proceeding. Without booting, use `2-startup_From_0008.bin` at 0x00080000, length 0x20000, file offset zero. Leave every intervening byte untouched. Stop on refusal or mismatch. Verify a complete pre-boot read against Installed in the README and the verifier in the guide. OS-only undo assumes intact original disk layout. Never select Erase drives for these tests.
- [ ] Capture image checks, board ID, EBU timing, clock fallback, boot time and volumes. Keep the automatic fallback if the EBU differs. Before audio tap Center, hold Down for one second, release, tap Up and test sleep/wake. Capture both press and release and any scanner recovery lines. If input fails, stop and compare a known RAM diagnostic on a fresh start.
- [ ] At low volume start a local WAV or AMR. The installed build initializes the DSP during boot. On a RAM build with deferred DSP, compare the keys across first initialization too. Repeat during pause, resume, volume and Back. Then try MP3. Save PLL, keypad rearm, underrun and DSP lines. Record mono speaker quality. Headset, MIDI and mixed streams remain unqualified. Record only supported routes. Stop if input disappears.
- [ ] Open a stock photo, test # and Back. Launch a small local JAR, exit, play music and launch again. Record heap at each step. Check long names, Russian text, battery display, idle, sleep and wake. Cancel the power menu once, then confirm Switch off and verify actual power loss. On an installed system check normal cold start and file persistence. A RAM session has different persistence. On the installed build check Center opens the grid, Down moves Browser to Terminal and End returns Home. Try a local page if available. Check cable OBEX on Data, Cache and Config as in section 6. Skip video, card paging and SGOLD2 benchmark commands.

## 8. Evidence to return

For each run mark **pass, fail, blocked or skipped**, with the first divergent action. Keep the raw reports even on failure. If supported, use `fw89 logs flush` after the run and copy `/data/fw89var/logs/dmesg.log`, `dmesg.old.log` and new crash logs. Capture serial replies separately because the log excludes shell replies. Save logs before another long run. Redact identifiers and credentials. Keep fullflash, private buffers, settings, personal media and unrelated user data off the report.

```text
Model / version / boot method / clock / battery / card
Check number / filename and hash / order / mode / output device
Expected / observed / first fault time / repeat count
Elapsed / displayed fps / JPEG per second / idle / gaps / heap
Log and line / dspNNN.txt / photo or recording / recovery
```
