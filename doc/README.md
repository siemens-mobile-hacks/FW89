# FW89 documents

The index of every document about FW89, by subject. New here? Read
[architecture.md](architecture.md), then [development.md](development.md). A new document gets its
line here; one about the hardware gets it in [hw/README.md](hw/README.md).

## The project

| Document | What it covers |
|---|---|
| [../README.md](../README.md) | what FW89 is, the phones, building and trying it |
| [../AGENTS.md](../AGENTS.md) | the rules for everyone who changes the code |
| [../BRIEF.md](../BRIEF.md) | how an agent works on one task |
| [architecture.md](architecture.md) | layers, boards, memory maps, start-up, subsystems |
| [decisions.md](decisions.md) | current design rules by subject, with stable references from the code |
| [roadmap.md](roadmap.md) | what is still open |
| [../THIRD_PARTY.md](../THIRD_PARTY.md) | every dependency, its license and revision; the license policy |
| [related-projects.md](related-projects.md) | projects and references outside this repository |

## Building and testing

| Document | What it covers |
|---|---|
| [development.md](development.md) | setup, building, adding code, the hardware kit, worktrees |
| [image-layout.md](image-layout.md) | why an update rewrites little of the flash: the fixed places of code and data |
| [testing.md](testing.md) | the check script, lint, host tests, the emulator driver and its tests, gdb |
| [adb.md](adb.md) | Android Debug Bridge clients over serial, native USB and Bluetooth PAN |
| [debug-console.md](debug-console.md) | serial output, the debug commands, FW89's own files on the phone |
| [emu-gaps/README.md](emu-gaps/README.md) | what the emulator doesn't model or gets wrong, one file per problem |
| [S68 stock serial](emu-gaps/2026-12-30-s68-stock-serial.md) | reproducing the OBEX connection failure with stock v31 |
| [SK65 keypad volume events](emu-gaps/2026-12-29-sk65-keypad-ghost-volume.md) | reproducing unexpected volume transitions with stock firmware |
| [Headset timing](emu-gaps/2026-12-29-brf6150-acl-clock.md), [radio status](emu-gaps/2026-12-29-brf6150-radio-queries.md), [link policy](emu-gaps/2026-12-29-btvirt-link-policy.md) | interpreting Bluetooth playback tests with btvirt |
| [ARM926 multiply operands](emu-gaps/2026-12-29-armv5-multiply.md) | checking assembly that passes emulated playback |
| [../tools/fw89img/README.md](../tools/fw89img/README.md) | the image tool: image layout, kept regions, emulator flashes |
| [../tools/boardgen/README.md](../tools/boardgen/README.md) | the generator of board data from `boards/*.toml` |
| [../tools/licenses/README.md](../tools/licenses/README.md) | separate firmware and package notices |

## On real phones

| Document | What it covers |
|---|---|
| [install.md](install.md) | backing up, trying from RAM, installing, updating, going back to the stock firmware |
| [system-updates.md](system-updates.md) | Signed system updates, managed packages and recovery |
| [updates.md](updates.md) | updates the phone installs by itself: the `.upd89` file and the updater |
| [s66-installation.md](s66-installation.md) | what an installation changes on the S66 |
| [sgold-install.md](sgold-install.md) | installing on any SGOLD phone with the web flasher |
| [sgold-start.md](sgold-start.md) | the SGOLD phones' Start piece, the same in every build, and the header of the firmware it starts |
| [s66-flasher.md](s66-flasher.md) | the S66: install and undo files made from its own backup |
| [hardware-bringup.md](hardware-bringup.md) | the hardware test checklist |
| [ramboot.md](ramboot.md) | running FW89 from RAM: building, loading, what it may write |
| [paging.md](paging.md) | RAM-boot images whose code is loaded from the card on demand |
| [logs.md](logs.md) | the system log, crash reports, why a phone went off |
| [field-reports/2026-12-26-s75-hang.md](field-reports/2026-12-26-s75-hang.md) | the S75 that stopped at Drive sizes without a report: cause and fixes |
| [hardware-profiling.md](hardware-profiling.md) | where video playback spends its time on a phone |
| [dsp-phone-bench.md](dsp-phone-bench.md) | how much ARM time playback leaves, by decoder |
| [uart-probe.md](uart-probe.md) | testing the serial cable's transfers |
| [../tools/ramboot/s75-usb/README.md](../tools/ramboot/s75-usb/README.md) | finding out why an S75 doesn't appear on USB |

## Apps and the UI

| Document | What it covers |
|---|---|
| [ui/README.md](ui/README.md) | every screen and key, the status bar, theme, icons, fonts |
| [ui/themes.md](ui/themes.md) | colour schemes, the `.7cscheme` format shared with 7cmOS |
| [ui/icon-packs.md](ui/icon-packs.md) | icon packs, the `.7cicons` format shared with 7cmOS |
| [ui/stock-t9.md](ui/stock-t9.md) | what each key does in the stock's text input: case, `#`, `*`, T9 |
| [display-path.md](display-path.md) | the ways from pixels to the panel, and measuring them |
| [../sdk/README.md](../sdk/README.md) | the SDK's calls |
| [../sdk/guide.md](../sdk/guide.md) | building programs, apps and packages |
| [apps-store.md](apps-store.md) | installed packages: the apps area, its format, linking, installing |
| [market.md](market.md) | App store, downloads and system updates |
| [browser.md](browser.md) | the web browser (Agave), HTTPS and the network configuration |
| [../apps/terminal/README.md](../apps/terminal/README.md) | the Terminal app's commands |
| [gsm-cell-monitor.md](gsm-cell-monitor.md) | the Cell monitor app |

## Sound, pictures and video

| Document | What it covers |
|---|---|
| [audiod.md](audiod.md) | the audio service |
| [audiod-decoders.md](audiod-decoders.md) | the audio formats and their decoders |
| [mediad.md](mediad.md) | the music library, tags, covers, playlists and the queue |
| [pictures.md](pictures.md) | the picture decoders and the viewer |
| [camera.md](camera.md) | taking photos, the camera driver, checking a phone |
| [video.md](video.md) | playing videos: formats, memory, speed, converting files |
| [video-recording.md](video-recording.md) | recording videos |

## The DSP

| Document | What it covers |
|---|---|
| [dsp-manager.md](dsp-manager.md) | starting, sharing and recovering the DSP |
| [dsp-toolchain.md](dsp-toolchain.md) | writing and testing code for the TeakLite |
| [mp3-dsp.md](mp3-dsp.md) | MP3 on the DSP, and direct output |
| [aac-dsp.md](aac-dsp.md) | AAC-LC on the DSP |
| [video-audio-dsp.md](video-audio-dsp.md) | the DSP's interpolation filter for sound, for files and videos |

## Java

| Document | What it covers |
|---|---|
| [java-games.md](java-games.md) | putting games on the phone and how they show |
| [java.md](java.md) | the VM, FW89's MIDP classes, speed and tests |
| [java-display.md](java-display.md) | how a MIDlet's frame reaches the panel |
| [java-siemens-api.md](java-siemens-api.md) | the Siemens classes and the JSRs beside MIDP |
| [java-siemens-keys.md](java-siemens-keys.md) | the stock's key codes, canvas sizes and properties |
| [java-vendor-api.md](java-vendor-api.md) | Nokia, Samsung, Motorola and LG classes and keys |
| [java-missing-classes.md](java-missing-classes.md) | stock classes FW89 doesn't have |

## Telephony, network, cable and Bluetooth

| Document | What it covers |
|---|---|
| [gsm.md](gsm.md) | GSM and GPRS: the stack, behaviour, tests, limits |
| [gsm-test-network.md](gsm-test-network.md) | the emulator's cell and a local Osmocom network |
| [sms-dat.md](sms-dat.md) | the stock's message store, SIM messages |
| [bluetooth.md](bluetooth.md) | Bluetooth for the user, and testing it |
| [pan-ssh.md](pan-ssh.md) | SSH over Bluetooth |
| [usb.md](usb.md) | the phone as a disk on USB |
| [obex.md](obex.md) | file access over the data cable |

## Power and storage

| Document | What it covers |
|---|---|
| [powerd.md](powerd.md) | the power service: battery, charging, backlight, keypad lock |
| [sleep.md](sleep.md) | the CPU clock and deep sleep |
| [power-wakeups.md](power-wakeups.md) | what wakes an idle phone |
| [storage.md](storage.md) | flash maps, `/data`, the memory card, safe file updates |
| [nor-validation.md](nor-validation.md) | NOR scheduling, measured latency, phone coverage and outstanding checks |

## Hardware and the stock firmware

| Document | What it covers |
|---|---|
| [hw/README.md](hw/README.md) | the index of the hardware facts, one file per topic, with their sources |
| [sgold-port.md](sgold-port.md) | the SGOLD phones (PMB8875): which models run what |
| [sgold-parity.md](sgold-parity.md) | what the SGOLD phones don't have yet |
| [stock-analysis.md](stock-analysis.md) | how to find out what each stock firmware supports |
| [stock-differences.md](stock-differences.md) | what FW89 does differently from the stock on purpose |
| [stock-code.md](stock-code.md) | vendor code in shared images, its sources and how the build verifies it |
