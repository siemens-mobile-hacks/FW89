# FW89 documents

The index of everything written about FW89, by subject. New here? Read
[architecture.md](architecture.md), then [development.md](development.md). A new document gets its
line here.

## The project

| Document | What it covers |
|---|---|
| [../README.md](../README.md) | what FW89 is, the phones, building and trying it |
| [../AGENTS.md](../AGENTS.md), [../BRIEF.md](../BRIEF.md) | the rules for everyone, and how an agent works on a task |
| [architecture.md](architecture.md) | layers, boards, flash and memory maps, start-up, subsystems |
| [decisions.md](decisions.md) | the design decisions (D1, D2, …) and their reasons |
| [roadmap.md](roadmap.md) | what is still open |
| [../THIRD_PARTY.md](../THIRD_PARTY.md) | every dependency, its license and revision; the license policy |

## Building and testing

| Document | What it covers |
|---|---|
| [development.md](development.md) | setup, building, adding code, the hardware kit, worktrees |
| [testing.md](testing.md) | the check script, lint, host tests, the emulator driver and its tests, gdb |
| [debug-console.md](debug-console.md) | serial output, debug commands, logs and FW89's files on the phone |
| [ramboot.md](ramboot.md) | running FW89 from RAM over the cable, without flashing |
| [paging.md](paging.md) | RAM-boot images whose code is loaded from the card on demand |
| [emu-gaps/README.md](emu-gaps/README.md) | what the emulator doesn't model or gets wrong |
| [../tools/fw89img/README.md](../tools/fw89img/README.md) | the image tool: image layout, kept regions, emulator flashes |
| [../tools/boardgen/README.md](../tools/boardgen/README.md) | the generator of board data from `boards/*.toml` |
| [../tools/licenses/README.md](../tools/licenses/README.md) | the license texts About shows |

## On real phones

| Document | What it covers |
|---|---|
| [hardware-bringup.md](hardware-bringup.md) | the steps for trying FW89 on a phone, their risks and status |
| [install.md](install.md) | flash installs on the EL71, E71, S75 and S68 |
| [updates.md](updates.md) | updates the phone installs by itself: the `.upd89` file and the updater |
| [s66-installation.md](s66-installation.md), [s66-flasher.md](s66-flasher.md) | installing on the S66 |
| [hardware-bringup.md](hardware-bringup.md) | the handset test checklist outside GSM |
| [hardware-profiling.md](hardware-profiling.md), [dsp-phone-bench.md](dsp-phone-bench.md) | measuring playback on a phone |
| [uart-probe.md](uart-probe.md) | the serial transfer diagnostic |
| [field-reports/](field-reports/) | what logs from real phones showed |

## Apps and the UI

| Document | What it covers |
|---|---|
| [ui/README.md](ui/README.md) | every screen and key, the status bar, theme, icons, fonts |
| [ui/stock-t9.md](ui/stock-t9.md) | how the stock's predictive editor behaves |
| [../sdk/README.md](../sdk/README.md) | the SDK's calls |
| [../sdk/guide.md](../sdk/guide.md) | building programs, apps and packages |
| [apps-store.md](apps-store.md) | installed packages: the apps area, its format, linking, installing |
| [browser.md](browser.md) | the web browser, HTTPS and the network configuration |
| [../apps/terminal/README.md](../apps/terminal/README.md) | the Terminal app's commands |
| [gsm-cell-monitor.md](gsm-cell-monitor.md) | the Cell monitor app |

## Sound, music and video

| Document | What it covers |
|---|---|
| [audiod.md](audiod.md) | the audio service |
| [audiod-decoders.md](audiod-decoders.md) | the decoder registry and the ARM decoders |
| [mp3-dsp.md](mp3-dsp.md), [aac-dsp.md](aac-dsp.md) | MP3 and AAC synthesis on the DSP |
| [mediad.md](mediad.md) | the music library, tags, covers, pictures |
| [video.md](video.md), [video-audio-dsp.md](video-audio-dsp.md) | the video player, and its sound on the DSP |

## Java

| Document | What it covers |
|---|---|
| [java-games.md](java-games.md) | putting games on the phone and how they show |
| [java.md](java.md) | the VM, MIDP and their port |
| [java-display.md](java-display.md) | drawing |
| [java-siemens-api.md](java-siemens-api.md), [java-siemens-keys.md](java-siemens-keys.md) | the Siemens classes and keys |
| [java-vendor-api.md](java-vendor-api.md) | Nokia, Samsung, Motorola and LG classes and keys |
| [java-missing-classes.md](java-missing-classes.md) | stock classes FW89 doesn't have |

## Telephony, network, cable and Bluetooth

| Document | What it covers |
|---|---|
| [gsm.md](gsm.md) | the GSM and GPRS implementation and its tests |
| [gsm.md](gsm.md) | the telephony design and its phases |
| [gsm.md](gsm.md) | what FW89 gives the SieGSM stack |
| [sms-dat.md](sms-dat.md) | the stock's message store |
| [bluetooth.md](bluetooth.md), [bluetooth.md](bluetooth.md) | Bluetooth, and what is planned for it |
| [pan-ssh.md](pan-ssh.md) | SSH over Bluetooth |
| [obex.md](obex.md) | file access over the data cable |

## Power and storage

| Document | What it covers |
|---|---|
| [powerd.md](powerd.md) | the power service: battery, charging, backlight, keypad lock |
| [sleep.md](sleep.md) | the CPU clock and deep sleep |
| [power-wakeups.md](power-wakeups.md) | what wakes an idle phone |
| [storage.md](storage.md) | flash maps, `/data`, the memory card, safe file updates |

## Hardware and the stock firmware

| Document | What it covers |
|---|---|
| [hw/README.md](hw/README.md) | the hardware facts, one file per topic, with their sources |
| [stock-analysis.md](stock-analysis.md) | the tools that read what each stock firmware supports |
| [stock-code.md](stock-code.md) | vendor code taken from the user's fullflash at build time |
| [research/flash-and-boot.md](hw/flash-and-boot.md) | the stock's flash layout and boot |
| [sgold-port.md](sgold-port.md), [sgold-parity.md](sgold-parity.md) | the x65/x75 phones (PMB8875): status, and the differences from the other images |
