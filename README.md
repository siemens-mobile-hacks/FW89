# FW89

FW89 is an open-source replacement firmware for Siemens and BenQ-Siemens phones built on the
Infineon PMB887x basebands (ARM926EJ-S). It replaces the stock firmware in the phone's firmware
slot and keeps the stock bootcore.

## Installed images

| Image | Phones |
| --- | --- |
| `sgold2-240x320` | EL71 and E71 |
| `sgold2-132x176` | S75 and S68 |
| `sgold-132x176` | S66 |

FW89 detects the phone at startup. Each emulator fullflash still uses the matching model's
stock backup. E71 support is experimental and has only been tested in the emulator.

After [toolchain setup](doc/development.md), build an E71 emulator flash with the following
commands. Use E71 v45 for the E71 backup. Setting `FW89_FULLFLASH_EL71` as well embeds the
EL71 audio resources in the same image.

```sh
export FW89_FULLFLASH_E71=/path/to/E71v45.bin
python3 tools/fw89.py build --board e71
python3 tools/fw89.py flash --board e71
```

Load `build/e71/flash.bin` on the `siemens-e71` profile in
[pmb887x-emu](https://github.com/Azq2/pmb887x-emu). Keep this file private and use it
only for emulation. It contains data from the backup.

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
- [Java games](doc/java-games.md): where to put J2ME games and how they are shown.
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
