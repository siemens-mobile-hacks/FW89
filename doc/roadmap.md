# Version 1 roadmap

**Version 1** is a media player with the phone shell around it, on the EL71 and the S75, in
pmb887x-emu ([decisions.md](decisions.md) D10). This file lists the milestones and tasks, the
order they can run in, and the risks. Each task has a brief in [tasks/](tasks/); the brief is
what a task agent works from.

## How the work runs

- **One agent per task**, in its own worktree `/workspace/FW89-wt/<name>` on branch
  `fw89-<name>`, following [BRIEF.md](../BRIEF.md). The coordinator session merges into `main`.
- **At most three tasks run at once (D15),** one per lane:

  | Lane | Covers |
  |---|---|
  | A — platform | boot, the NuttX port, flash, power |
  | B — tooling and drivers | image tools, board data, display, keypad, card, UI framework |
  | C — research, media, design | spikes, mockups, DSP, codecs, tags |

- **A task is done** when its acceptance checks pass and the coordinator has merged it. A task
  that hits an emulator gap writes it up in [emu-gaps/](emu-gaps/) and stops that item (D13).

## Milestones

| Milestone | Result | Tasks |
|---|---|---|
| M0 Foundations | Repo and toolchain, emulator driver, approved mockups, the facts needed to boot, NuttX and DSP spikes | T0.1–T0.4, S0.1–S0.3 |
| M1 First light | FW89's own code prints a banner on both phones, started by the stock bootcore | T1.1–T1.3 |
| M2 NuttX | NuttX shell and its OS test pass on both phones; one command builds images | T2.1–T2.3 |
| M3 Drivers | Flash file system, display, keys, card, RTC/battery/PMIC, DSP sound | T3.1–T3.6 |
| M4 Framework | Bus, settings, UI framework, power service, SDK | T4.1–T4.4 |
| M5 Media | Decoders (DSP and ARM), audio service, tags and library, the player | T5.1, T5.1d, T5.2–T5.4 |
| M6 Shell | Idle and menu, file manager, settings, power screens | T6.1–T6.4 |
| M7 Version 1 | Both phones at parity, budgets met, ELF loader, hardware checklist | T7.1–T7.4 |

## Tasks

| ID | Lane | Task | Depends on | Acceptance in short |
|---|---|---|---|---|
| [T0.1](tasks/T0.1-repo-skeleton.md) | B | Repo skeleton, submodules, toolchain install script, `scripts/check.sh` with lint | – | `scripts/check.sh` passes; toolchain script works in a fresh container |
| [S0.1](tasks/S0.1-nuttx-arm926-spike.md) | A | Can NuttX run an out-of-tree ARM926 chip? | – | Go/fallback write-up in doc/spikes/ |
| [S0.2](tasks/S0.2-dsp-facts.md) | C | DSP facts: EL71 audio in full; S75 stream and PCM playback only; free DSP memory, rates, AMR | – | doc/hw/dsp-*.md with addresses |
| [S0.3](tasks/S0.3-dsp-toolchain-spike.md) | C | Choose a TeakLite toolchain; run FW89 DSP code next to the stock stream | S0.2 | A FW89 DSP routine answers a command in the emulator |
| [T0.2](tasks/T0.2-emulator-driver.md) | B | Emulator driver (from es89 emu.py) and an audit of the emulator's models | T0.1 | Stock EL71 and S75: screenshot, key script, WAV; gaps written up |
| [T0.3](tasks/T0.3-ui-mockups.md) | C | Interactive mockup page; **owner approval** | – | Owner signs off; tokens JSON committed |
| [T0.4](tasks/T0.4-boot-handover-facts.md) | A | CPU state at the bootcore's jump; clocks, EBU, SDRAM, PMIC watchdog facts | – | doc/hw/boot-handover.md, clocks.md, ebu-sdram.md, watchdog.md |
| [T0.5](tasks/T0.5-parallel-check.md) | B | Faster check.sh: emulator tests in parallel with a job limit | – | 3 parallel runs match the serial results |
| [T1.1](tasks/T1.1-fw89img.md) | B | Image tool: board check, kept regions, DSP extraction, flash merge | T0.1 | Tests on copies of EL71v45 and S75v40 |
| [T1.2](tasks/T1.2-boardgen.md) | B | Board generator and `boards/*.toml` | T0.1 | Output matches the bsp's generated headers |
| [T1.3](tasks/T1.3-bare-hello.md) | A | Bare-metal first light: header, head.S, watchdogs, clocks, SDRAM, polled UART | T0.4, T1.1, T1.2, T0.2 | Banner and SDRAM test on both phones |
| [T2.1](tasks/T2.1-nuttx-port.md) | A | NuttX chip and board: MMU, VIC, timer, serial (NuttX's own SVC handler, D17) | S0.1, T1.3 | NSH prompt, `ostest` passes on both phones |
| [T2.2](tasks/T2.2-build-pipeline.md) | B | `tools/fw89.py build`, CMake userland, image; boot test in check.sh | T2.1 | check.sh builds and boots both phones |
| [T2.3](tasks/T2.3-hal-test-harness.md) | B | Bare-metal HAL tests over serial boot | T1.3 | HAL tests run and report TAP |
| [T3.1](tasks/T3.1-nor-littlefs.md) | A | NOR driver, MTD, littlefs at `/data` (replaced by sieffs, D67/D68) | T2.1 | Files survive reboot; power-cut test |
| [T3.1b](tasks/T3.1b-data-updates.md) | A | Safe file updates on `/data` (the littlefs `metadata_max` patch went with D68) | T3.1, T4.1 | Settings survive 20 power cuts; update rate kept |
| [T3.2](tasks/T3.2-display.md) | B | DIF, DMA, JBT6K71 and SSD1286, backlight | T2.2 | Test-pattern screenshots match goldens |
| [T3.2c](tasks/T3.2c-w2182-setup.md) | A | S75: the W2182 set-up (display, audio through I2S, flash LED off) | H1 | Owner's S75 shows a picture and plays sound, flash off |
| [T3.3](tasks/T3.3-keypad.md) | B | Keypad, END via the PMIC, slider, key roles | T2.2 | Key script gives the expected event log |
| [T3.4](tasks/T3.4-sd-card.md) | B | MMCI, SD protocol, FAT at `/card` | T3.3 | Card image and directory read and write |
| [T3.4b](tasks/T3.4b-mmc-cards.md) | B | MMC and RS-MMC cards (the S75's socket) | T3.4 | An MMC card mounts and reads/writes like SD |
| [T3.5](tasks/T3.5-rtc-adc-pmic.md) | A | RTC, ADC battery, PMIC core, watchdog policy, power-off | T3.1 | Time survives reboot; battery reads in range |
| [T3.5b](tasks/T3.5b-charging-switch-off.md) | A | Charger detection and charging control as the stock does; stock switch-off sequence | T3.5 | Facts with sources; switch-off trace matches stock |
| [T3.6](tasks/T3.6-dsp-manager-pcm.md) | C | DSP manager, PCM output, PMIC audio routing | T2.1, S0.2 | 440 Hz tone captured with correct pitch and length |
| [T4.1](tasks/T4.1-lib-core.md) | A | lib: bus, settings store, paths, text | T2.2 | Host tests |
| [T4.2](tasks/T4.2-ui-framework.md) | B | LVGL port, app manager, theme, fonts, i18n, multi-tap | T3.2, T3.3, T0.3, T4.1 | Screen goldens per density; RAM and flash report |
| [T4.2b](tasks/T4.2b-s75-pixel-fonts-icons.md) | B | S75: pixel fonts and pixel-art icons (D35); owner approves a sample sheet first | T4.2, T4.4 | Sheet approved; no anti-aliased text or icons on the S75; EL71 unchanged |
| [T3.5c](tasks/T3.5c-charging-per-phone.md) | A | Stock charging state machine decoded and followed on the S75, S68 and E71, as on the EL71 (D98) | T3.5b, D98 | Per-phone facts; parity test passes; charging refused until decoded (2026-12-15: facts 61-68, charging on on the E71, S75 and S68, the emulator parity test on all three, the per-phone parameters in `boards/<b>.toml`; open: a stock trace with a charger, the first charge on hardware) |
| [T4.3](tasks/T4.3-powerd.md) | A | Power service: gauge, low battery, backlight, keylock, sleep, charge mode | T3.5, T3.5b, T4.1 | Screenshots and traces |
| [T4.3c](tasks/T4.3c-sccu-deep-sleep.md) | A | Deep sleep through the SCCU, as the stock does (**in review**: built and verified in the emulator on the EL71, S75 and S68, on at boot (D86 accepted 2026-12-19); hardware measurement with the owner; the sleep with layer 1 off planned, D-next) | T4.3, the emu gap on the GSM timer in the SCCU sleep | Sleeps while camped, wakes for every paging block; current measured on the owner's phone |
| T4.6b | A | Audio routing through the stock audio script, run by FW89's own interpreter (D85, [S-audio-scripts](spikes/S-audio-scripts.md)) (**acceptance passed 2026-12-12** on el71, s75 and s68, tables and graphs removed; the script is per phone in the stock region, chosen by the detected board, so the shared S75+S68 image works; open: the S75 call-end 4D and the ExtLSMic client, audio-scripts.md facts 52 and 54) | S-audio-scripts, D84 install-time stock data | Playback, MIDI, volume and the switch-on melody on all three phones give the traced PMIC writes and DSP commands; route.c tables and personality graphs removed |
| T4.6c | A | FW89's own routing description replaces the stock script (D85); the script stays only as a test oracle (the oracle's use: [audio-scripts.md](hw/audio-scripts.md), "Oracle (T4.6c)"; test/emu/audio_route_test.py is the trace comparison to keep) | T4.6b | Every scenario FW89 uses matches the simulated script; install packages no longer carry the script |
| [T4.4](tasks/T4.4-sdk.md) | A | SDK v0.1 and the SVC behaviour test (D17) | T4.2, T4.1 | Apps build against the SDK only |
| [T4.4b](tasks/T4.4b-fixes-from-s9.1.md) | A | Fixes from S9.1: FAT full-length 8.3 names, SDK table struct returns, debug command stack | T3.4, T4.4 | Card test, table self-test |
| [T5.1](tasks/T5.1-arm-codecs.md) | C | ARM fallback decoders and the decoder registry (host first) | S0.2 | Golden decodes within tolerance |
| [T5.1d](tasks/T5.1d-dsp-decoders.md) | C | FW89 DSP decoders, FLAC first | S0.3, T3.6, T5.1, T3.1 | Bit-exact PCM hashes; preferred by the registry |
| [T5.2](tasks/T5.2-audiod.md) | C | Audio service: buffering, resampling, volume, EQ, routing | T3.6, T5.1, T4.1 | WAV matches reference; EQ changes the spectrum |
| [T5.3](tasks/T5.3-media-metadata.md) | C | Tags, encodings, cover art, library index (host first) | T0.1 | Fixture tests |
| [T5.4](tasks/T5.4-player-app.md) | C | Player app and background control | T5.2, T5.3, T4.4 | Plays from the card; controls from idle and keys |
| [T6.1](tasks/T6.1-idle-menu.md) | B | Idle screen, main menu, keypad lock | T4.4, T4.3 | Scripted flows match goldens on both phones |
| [T6.2](tasks/T6.2-file-manager.md) | B | File manager | T4.4, T3.4 | Copy, move, delete, rename flows |
| [T6.3](tasks/T6.3-settings-about.md) | A | Settings and About (with licenses) | T4.4, T4.3 | Settings persist across reboot |
| [T6.4](tasks/T6.4-power-screens.md) | A | Power-off, charging and low-battery screens | T4.3, T4.4 | Scripted flows and PMIC traces |
| [T7.1](tasks/T7.1-two-board-parity.md) | B | EL71 and S75 at parity; full v1 walkthrough | M6 | Full walkthrough on both phones |
| [T7.2](tasks/T7.2-budgets.md) | A | RAM, flash and CPU budgets, 8 MiB build | M6 | Budget report; 8 MiB configuration boots |
| [T7.3](tasks/T7.3-elf-loader.md) | A | ELF loader (stretch goal) | T4.4 | A test app loads from `/card` |
| [T7.3a](tasks/T7.3a-app-area.md) | A | Reserve the app area in the flash map (D43: 8 MiB on both phones) | S9.2 | Region erased in images; check.sh (options and OTA design: [rom-elf-apps](research/rom-elf-apps.md), on hold) |
| [T7.4](tasks/T7.4-hardware-checklist.md) | C | Hardware bring-up checklist for the owner | T3.5, T3.6, T4.3, T7.5 | Checklist reviewed by the owner |
| [T7.5](tasks/T7.5-ram-boot.md) | A | RAM-boot builds over UART: no flash write code, stock PMIC writes only (D38) | T3.5 | Both phones UART-boot in the emulator; flash unchanged |
| [T7.6](tasks/T7.6-fixed-emu-gaps.md) | A | Follow up the 26 emulator gaps fixed upstream, then drop them from the docs | pmb887x-emu 902ba35e62 | No doc names a fixed gap; the checks listed in the task run |

## Order

Critical path: **T0.1 → T1.1/T1.2 → T1.3 → T2.1 → T2.2 → T3.2/T3.3 → T4.2 → T4.4 → T6.x → T7.1.**

T0.4 must be done before T1.3, and S0.1 before T2.1. Lane C keeps the DSP, codec, media and
design work moving on the host while lane A brings the platform up.

A possible sequence of waves (at most three tasks at a time):

| Wave | Lane A | Lane B | Lane C |
|---|---|---|---|
| 1 | T0.4 | T0.1 | T0.3 (owner review runs in the background) |
| 2 | S0.1 | T0.2 | S0.2 |
| 3 | T1.3 (after T1.1 and T1.2) | T1.1, then T1.2 | S0.3 |
| 4 | T2.1 | T2.3 | T5.3 |
| 5 | T3.1 | T2.2 | T5.1 |
| 6 | T3.5 | T3.2, then T3.3 | T3.6 |
| 7 | T4.1 | T3.4 | T5.1d |
| 8 | T4.3 | T4.2 | T5.2 |
| 9 | T4.4 | (T4.2 follow-ups) | T7.4 |
| 10 | T6.3, T6.4 | T6.1, T6.2 | T5.4 |
| 11 | T7.2, T7.3 | T7.1 | – |

## Risks

| # | Risk | Mitigation |
|---|---|---|
| 1 | NuttX's ARM9 code has bit-rotted, or an out-of-tree custom chip doesn't work | S0.1 runs first. Fallback: the chip directory carries its own ARM9 vector and context-switch code. NuttX itself stays unmodified. |
| 2 | No room or no toolchain for DSP decoders (about 1.3k words free) | Overlays via WRITE_PROG; ARM decoders built in parallel (D11) |
| 3 | The S75's DSP stream uses a different command sequence than the EL71's, the bsp has no S75 audio test, and the emulator doesn't fully model S75 audio | S0.2 finds the S75's PCM playback sequence only; full audio work is EL71-first; per-board personalities; the rest waits for the emulator (D11) |
| 4 | Emulator gaps: PMIC watchdog, power-off, charger and lights; headset key; battery variation | T0.2 audits early; acceptance uses I2C/GPIO traces where an effect isn't modelled; gaps reported (D13) |
| 5 | `/data` on 128–256 KiB NOR blocks: space use, reclaim pauses | sieffs, the phones' own file system (D67, D68): a small file costs its bytes and one index entry; pack files for caches; deep audio buffers |
| 6 | Code runs from the same flash that `/data` programs | Separate read-while-write banks; flash code in RAM; T3.1 verifies the partitions on both chips |
| 7 | Real-hardware safety: PMIC watchdog window, charging, kept regions | Tools verify kept regions byte by byte; owner review; T7.4 checklist; hardware sessions only with the owner |
| 8 | Licensing: Siemens data slipping into the repo, a GPL dependency sneaking in | Blob guard in check.sh, facts-only reverse engineering (D14), THIRD_PARTY.md reviewed in T7.1 |
| 9 | Speed on the ARM926 (AAC plus UI); the emulator isn't cycle-accurate | ARMv5E assembly in the decoders, ARM code for codecs and Thumb for UI, DSP decoders; real speed is checked in the hardware phase |
| 10 | Font flash cost for broad Unicode | Configurable ranges, low-bpp CJK fallback; measured in T4.2 |
| 11 | The two phones' bootcores jump differently (S75 entry pointer leads to a trampoline) | The image carries both forms. T0.4 confirmed: both bootcores jump through 0x38 |

## Assumptions to verify

Each has a task that checks it.

| Assumption | Checked in |
|---|---|
| The bootcores check only `CJKT` and don't look at the FFS or the firmware contents | T0.4, T1.3 |
| The CPU state at the jump: MMU, caches, clocks, SDRAM already set up or not | T0.4 |
| Read-while-write bank layout of the ST M58PR512LE (EL71) and the two Intel chips (S75); the second S75 chip at A2000000 | T3.1, T1.1 |
| What memory is at address 0 after the boot ROM is unmapped (low vectors), or high vectors are needed | T2.1 |
| Whether STM can raise a compare interrupt | T2.1 |
| The S75's kept regions and stock-stream address | T1.1, S0.2 |
| NuttX: custom ARM926 chip, `make export`, atomics without LDREX/STREX | S0.1 |
| TeakLite vs TeakLite II instruction differences for the candidate toolchains | S0.3 |

## SGOLD (D2, D92)

The S66 runs FW89 in the emulator; its open items and the plan for the other x65/x75 phones are in
[sgold-port.md](sgold-port.md).

## After v1: telephony (D30)

Plan: [telephony-plan.md](telephony-plan.md). GSM and GPRS on Osmocom's upper stack with
FW89's own layer 1; the phases are G0 spikes, G1 register, G2 GPRS data, G3 SMS, G4 voice, G5
real-network features, G6 hardware. The spikes run now in spare agent slots:

| ID | Lane | Task | Depends on | Acceptance |
|---|---|---|---|---|
| [S8.1](tasks/S8.1-emulator-gsm-audit.md) | C | Emulator GSM audit, network tools | – | Stock phones on both networks, documented and scripted |
| [S8.2](tasks/S8.2-gsm-l1-facts.md) | C | GSM layer-1 facts | – (S8.1 helps) | `doc/hw/gsm-l1.md`; bare-metal sync test prints the cell's BSIC |
| [S8.3](tasks/S8.3-osmocom-port.md) | A | Osmocom upper stack on NuttX | – | Builds behind a switch; licence inventory; RAM/flash numbers |


## Tabled

Ideas worked out far enough to start, waiting for the owner to schedule them.

### SSH and SFTP over the serial cable

*Tabled by the owner on 2026-12-18. Start after the OBEX speed negotiation (branch
fw89-obex-speed) lands, since both change who owns the cable's port.*

- **Transport.** Dropbear ([pan-ssh.md](pan-ssh.md)) needs only a byte stream. A console or AT
  command, in the manner of `AT^SQWE` for OBEX ([obex.md](obex.md)), hands USART0 to one Dropbear
  session, run as for an inetd connection. The session's end, or `+++` with the guard
  times, gives the port back to the console. The PC needs only OpenSSH:
  `ssh -o ProxyCommand="socat - /dev/ttyUSB0,b921600,raw,echo=0" fw89@phone`, or a helper or
  sieobex option that sends the switch command first.
- **Speed.** The line limits it, not the cipher: the ARM926 encrypts far faster than 921600
  baud (about 90 KB/s) carries, and SSH framing costs a few percent. With the negotiated speed
  it matches OBEX.
- **Login.** As on PAN: a per-session password chosen on the phone, or a key.
- **SFTP.** Dropbear hands the `sftp` subsystem to an external `sftp-server`. FW89 would add one
  as a built-in program, started the way Dropbear starts NSH. OpenSSH's `sftp-server` is
  BSD-licensed and about 30–50 KB. That gives `sftp`, `scp` (OpenSSH's scp now uses SFTP), `sshfs`
  and file managers, over the cable and over PAN alike.
- **Costs.** About 30–50 KB of image. The console is unavailable while a session holds the port,
  as in OBEX mode today.
