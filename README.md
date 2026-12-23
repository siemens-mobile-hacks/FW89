# FW89

FW89 is an open-source replacement firmware for Siemens and BenQ-Siemens phones built on the
Infineon PMB887x basebands (ARM926EJ-S). It replaces the stock firmware in the phone's firmware
slot and keeps the stock bootcore. It has a phone shell with calls and messages, a music and video
player, a file manager, Java games, a text browser, Bluetooth and small utilities, on NuttX, LVGL
and the Osmocom GSM stack.

## Phones

| Phones | Image | State |
| --- | --- | --- |
| EL71, E71 | `sgold2-240x320` | the full feature set; both have run on real phones |
| S75, S68 | `sgold2-132x176` | the full feature set but for taking pictures on the S75 (the S68 has no camera); both have run on real phones |
| S66 and other x65/x75 phones with the PMB8875 | `sgold-132x176` | emulator only; no telephony, browser or video ([doc/sgold-port.md](doc/sgold-port.md)) |

One image serves every phone in its row: FW89 detects the phone at startup.

**FW89 is experimental.** It is developed and accepted in the
[pmb887x-emu](https://github.com/Azq2/pmb887x-emu) emulator, and much of it is unverified on real
phones. Read [doc/hardware-bringup.md](doc/hardware-bringup.md) before trying it on one, and keep a
full backup of its flash. Charging in particular has an
[open issue](doc/hw/charging-overvoltage.md).

## Build it and try it in the emulator

1. Set up the tools and the submodules: [doc/development.md](doc/development.md#setup).
2. Point FW89 at your own flash dumps (fullflashes). An image carries stock data of each of its
   phones, such as the DSP's startup code, so it needs a dump of every one:

   ```sh
   export FW89_FULLFLASH_EL71=/path/to/EL71v45.bin
   export FW89_FULLFLASH_E71=/path/to/E71v45.bin
   ```

3. Build the image, and a flash for the emulator from your dump:

   ```sh
   python3 tools/fw89.py build --board el71
   python3 tools/fw89.py flash --board el71
   ```

4. Start `build/el71/flash.bin` with the emulator's `siemens-el71` device, directly or with
   [tools/emu/emu.py](doc/testing.md#emulator-driver).

The other phones work the same way: `--board e71`, `s75` or `s68`, each with its own dump. Keep the
flash file private and use it only in the emulator: it contains data from your phone's backup.

## Documents

- [doc/README.md](doc/README.md): the index of all documents.
- [doc/architecture.md](doc/architecture.md): layers, flash image, boot, subsystems.
- [doc/development.md](doc/development.md) and [doc/testing.md](doc/testing.md): building, adding
  code, checks and emulator tests.
- [sdk/README.md](sdk/README.md) and [sdk/guide.md](sdk/guide.md): writing apps for FW89.
- [doc/hardware-bringup.md](doc/hardware-bringup.md): FW89 on a real phone.
- [doc/roadmap.md](doc/roadmap.md): what is still open.
- [AGENTS.md](AGENTS.md) and [BRIEF.md](BRIEF.md): the rules for everyone working on FW89, people
  and agents.

## License

FW89's own code is MIT licensed ([LICENSE](LICENSE)). Third-party components keep their licenses;
see [THIRD_PARTY.md](THIRD_PARTY.md). Every image contains phoneME, the Java VM (GPL-2.0-only), so
**an image is GPL-2.0 as a whole** ([D61](doc/decisions.md), [java.md](doc/java.md)), and all but
the SGOLD one the Osmocom telephony stack ([D66](doc/decisions.md)), which makes it AGPL-3.0. FW89
never contains Siemens code: parts that cannot be rewritten, such as the DSP startup stream, are
taken from the user's own fullflash at build time.
