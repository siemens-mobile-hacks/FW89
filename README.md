# FW89

FW89 is an open-source replacement firmware for Siemens and BenQ-Siemens phones built on the
Infineon PMB887x basebands (ARM926EJ-S). It replaces the stock firmware in the phone's firmware
slot and keeps the stock bootcore. The first phone is the BenQ-Siemens EL71; version 1 also runs
on the Siemens S75.

**Status:** design. Nothing is built yet. Version 1 is a media player with the phone shell around
it (idle screen, menu, file manager, settings, power and charging). It is developed on the
[pmb887x-emu](https://github.com/Azq2/pmb887x-emu) emulator first and goes to real
phones later.

## Documents

- [Decisions](doc/decisions.md): what was decided, when and why.
- [Architecture](doc/architecture.md): layers, flash image, boot, subsystems.
- [Roadmap](doc/roadmap.md): milestones, tasks, dependencies and risks for version 1.
- [Development](doc/development.md): toolchain setup, third-party pins, checks, worktrees.
- [Task briefs](doc/tasks/): one brief per roadmap task.
- [Research](doc/research/): what is known about the hardware, the stock firmware, the DSP, the
  emulator and related projects, with sources.
- [Hardware facts](doc/hw/) and [emulator gaps](doc/emu-gaps/): written while working.
- [Hardware bring-up checklist](doc/hardware-bringup.md): how the owner tries FW89 on the real
  phones (RAM boot first), what has been done, and what to watch.
- [Third-party code](THIRD_PARTY.md): dependencies and the license policy.
- [AGENTS.md](AGENTS.md) and [BRIEF.md](BRIEF.md): rules for everyone working on FW89, people and
  agents.

## License

FW89's own code is MIT licensed ([LICENSE](LICENSE)). Third-party components keep their licenses;
see [THIRD_PARTY.md](THIRD_PARTY.md). Every image contains phoneME, the Java VM (GPL-2.0-only),
so **an image is GPL-2.0 as a whole** ([D61](doc/decisions.md), [java.md](doc/java.md)), and
the Osmocom telephony stack, in every image too ([D66](doc/decisions.md)), makes it AGPL-3.0.
FW89 never contains Siemens code: parts that cannot be
rewritten, such as the DSP startup stream, are taken from the user's own fullflash at build time.
