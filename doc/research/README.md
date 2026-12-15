# Research

What was known on 2026-12-06, when FW89 was designed. Each file names its sources: paths in
/workspace, Ghidra addresses in the EL71v45 program, or web pages. "(inference)" marks a
conclusion that no source states directly. "(unverified)" marks a claim nobody has checked.

| File | Contents |
|---|---|
| [hardware.md](hardware.md) | EL71 and S75 hardware, the other target phones, memory map, datasheets |
| [schematics.md](schematics.md) | Index of the service schematics, platform per model, later SGOLD2 targets compared |
| [flash-and-boot.md](flash-and-boot.md) | Flash layout, how the bootcore starts the firmware, protected regions |
| [stock-firmware.md](stock-firmware.md) | How the stock EL71 firmware is built: RTOS, layers, components |
| [dsp.md](dsp.md) | The TeakLite DSP: mask ROM, startup stream, command interface, audio path |
| [emulator.md](emulator.md) | What pmb887x-emu models, how to drive it, known gaps |
| [emulator-audit.md](emulator-audit.md) | T0.2: the emulator checked with the stock firmware |
| [emulator-gsm.md](emulator-gsm.md) | S8.1: the GSM model, the built-in cell and the Osmocom network with the stock phones |
| [el71-research-review.md](el71-research-review.md) | 2026-12-14: the Symbian-port EL71 research checked against FW89 and the stock firmware, with a prioritised list of improvements |
| [ecosystem.md](ecosystem.md) | The bsp, related projects, file formats, prior art, toolchains |
| [rom-elf-apps.md](rom-elf-apps.md) | 2026-12-15: non-core apps in the 8 MiB apps partition: loading options measured, OTA update design; on hold |

Hardware facts found while working go to [../hw/](../hw/), emulator problems to
[../emu-gaps/](../emu-gaps/). These research files are a snapshot: correct them when a fact turns
out wrong, and say so in the commit message.
