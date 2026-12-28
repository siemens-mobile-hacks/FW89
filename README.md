# FW89

FW89 is an open-source replacement firmware for Siemens and BenQ-Siemens phones built on the
Infineon PMB887x basebands (ARM926EJ-S). It replaces the stock firmware in the phone's firmware
slot and keeps the stock bootcore. It has a phone shell with calls and messages, a music and video
player, a file manager, Java games, a web browser, Bluetooth and small utilities, on NuttX, LVGL
and the Osmocom GSM stack.

## Phones

| Phones | Image | State |
| --- | --- | --- |
| EL71, E71 | `sgold2-240x320` | the full feature set; both have run on real phones |
| S75, S68, C81 | `sgold2-132x176` | the full feature set but for taking pictures on the S75 and C81 (the S68 has no camera); the S75 and S68 have run on real phones, the C81 only in the emulator |
| S66, S65, CX70 and other phones with the PMB8875 ([list](doc/sgold-port.md#phones)) | `sgold-132x176` | telephony, Bluetooth, USB and the camera included, with [some gaps](doc/sgold-parity.md); the S66 and CX70 have started on real phones, the others only in the emulator |

One image serves every phone in its row: FW89 detects the phone at startup.

**FW89 is experimental.** It is developed and accepted in the
[pmb887x-emu](https://github.com/Azq2/pmb887x-emu) emulator, and much of it is unverified on real
phones. Read [doc/install.md](doc/install.md) before trying it on one, and keep a full backup of its
flash. Charging in particular has an
[open issue](doc/hw/charging-overvoltage.md).

To build install files with Docker, see [the Docker kit command](doc/development.md#docker-kit-builds).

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

The E71, S75, S68 and C81 work the same way: `--board e71`, `s75`, `s68` or `c81`; the last three share
an image and need `FW89_FULLFLASH_S75`, `FW89_FULLFLASH_S68` and `FW89_FULLFLASH_C81`. The S66 is described in
[doc/sgold-port.md](doc/sgold-port.md#working-in-the-emulator). Keep the flash file private and use
it only in the emulator: it contains data from your phone's backup.

## Documents

- [doc/README.md](doc/README.md): the index of all documents.
- [doc/architecture.md](doc/architecture.md): layers, flash image, boot, subsystems.
- [doc/development.md](doc/development.md) and [doc/testing.md](doc/testing.md): building, adding
  code, checks and emulator tests.
- [sdk/README.md](sdk/README.md) and [sdk/guide.md](sdk/guide.md): writing apps for FW89.
- [doc/install.md](doc/install.md) and [doc/hardware-bringup.md](doc/hardware-bringup.md):
  installing FW89 on a real phone, and what to check there.
- [doc/roadmap.md](doc/roadmap.md): what is still open.
- [AGENTS.md](AGENTS.md) and [BRIEF.md](BRIEF.md): the rules for everyone working on FW89, people
  and agents.

## License

FW89's own code is MIT licensed ([LICENSE](LICENSE)). Third-party components keep their licenses;
see [THIRD_PARTY.md](THIRD_PARTY.md). Every image comes with phoneME, the Java VM (GPL-2.0-only), so
**an image is GPL-2.0 as a whole** ([D61](doc/decisions.md), [java.md](doc/java.md)), and all but
the SGOLD one the Osmocom telephony stack ([D66](doc/decisions.md)), which makes it AGPL-3.0. Agave,
the web browser among the default packages, has code under the LGPL
([doc/browser.md](doc/browser.md)); its package's `LICENSES.txt` says where the source is. FW89
never contains Siemens code: parts that cannot be rewritten, such as the DSP startup stream, are
taken from the user's own fullflash at build time.
