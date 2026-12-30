# FW89

FW89 is an open-source replacement firmware for Siemens and BenQ-Siemens phones built on the
Infineon PMB887x basebands (ARM926EJ-S). It replaces the stock firmware in the phone's firmware
slot and keeps the stock bootcore. It has a phone shell with calls and messages, a music and video
player, a file manager, Java games, a web browser, Bluetooth and small utilities, on NuttX, LVGL
and the Osmocom GSM stack.

## Phones

| Phones | Kit image | State |
| --- | --- | --- |
| EL71, E71 | `sgold2-240x320` | the full feature set; both have run on real phones |
| S75, S68, C81 | `sgold2-132x176` | the full feature set but for taking pictures on the S75 and C81 (the S68 has no camera); the S75 and S68 have run on real phones, the C81 only in the emulator |
| S66, S65, CX70 and other phones with the PMB8875 ([list](doc/sgold-port.md#phones)) | `sgold` | telephony, Bluetooth, USB and the camera included, with [some gaps](doc/sgold-parity.md); the S66 and CX70 have started on real phones, the others only in the emulator |

One image serves every phone in its row: FW89 detects the phone at startup.

**FW89 is experimental.** It is developed and accepted in the
[pmb887x-emu](https://github.com/Azq2/pmb887x-emu) emulator, and much of it is unverified on real
phones. Read [doc/install.md](doc/install.md) before trying it on one, and keep a full backup of its
flash. Charging in particular has an
[open issue](doc/hw/charging-overvoltage.md).

The [FW89-stock-resources](https://github.com/siemens-mobile-hacks/FW89-stock-resources)
submodule supplies verified vendor resources for every shared image. A stock backup, if
provided, takes precedence for its model. Build all shared install and update files without
a phone backup using
`tools/docker-kit.sh --kit ../my-kit` or, with the native toolchain,
`tools/kit.py --kit ../my-kit --flasher-only`. Add `--image sgold2-240x320` to build only the EL71/E71 image.
See [Docker kit builds](doc/development.md#docker-kit-builds).

## Build it and try it in the emulator

1. Set up the tools and the submodules: [doc/development.md](doc/development.md#setup).
2. Point FW89 at your phone's stock backup. For example, for an EL71 use

   ```sh
   export FW89_FULLFLASH_EL71=/path/to/EL71v45.bin
   ```

3. Build the image, and a flash for the emulator from your dump:

   ```sh
   python3 tools/fw89.py build --board el71
   python3 tools/fw89.py flash --board el71
   ```

4. Start `build/el71/flash.bin` with the emulator's `siemens-el71` device, directly or with
   [tools/emu/emu.py](doc/testing.md#emulator-driver).

For E71, S75, S68 or C81, change the board name and set the corresponding
`FW89_FULLFLASH_<PHONE>` variable. The S66 is described in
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
see [THIRD_PARTY.md](THIRD_PARTY.md). Installed firmware ships phoneME, the Java VM
(GPL-2.0-only), which makes the image GPL-2.0 as a whole ([D61](doc/decisions.md), [Java licensing](doc/java.md#licence)).
Images that include the Osmocom telephony stack are AGPL-3.0 as a whole. These include installed
firmware on both SGOLD and SGOLD2 and the SGOLD2 RAM boot
([firmware targets](doc/decisions.md#d66-features-by-firmware-target)). Agave,
the web browser among the default packages, has code under the LGPL
([doc/browser.md](doc/browser.md)); the separate `build/<image>/notices/agave.txt` lists the source location. The
[stock firmware resources](third_party/stock-resources) are proprietary and excluded
from FW89's MIT license.
