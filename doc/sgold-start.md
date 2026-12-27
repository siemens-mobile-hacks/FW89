# The Start piece of the SGOLD phones

The SGOLD phones' firmware lies in two places: one sector at flash offset 0x80000, where the bootcore looks, and the
body from 0x840000 on. The calibration and the stock's partition tables between them stay
([hw/sgold-flash.md](hw/sgold-flash.md)). The sector is the **Start**: 1.2 KiB of assembly
([os/start/start.S](../os/start/start.S)), **the same bytes in every build**, written once per phone. All that changes from
build to build is in the body, so a new version is one file.

The other phones have no Start: their image is one run from 0x80000.

## What the Start holds

| Offset | Contents |
|---|---|
| 0x00–0x3F | what the bootcore jumps through and checks ([architecture.md](architecture.md#image-layout)) |
| 0x40–0x5F | an FW89 header without a version, git id or date. FW89 from before the Start asks for one here when it installs an `.upd89`; its size, 0x7C0100, is one every update passes with |
| 0xE0 | `"STRT"`, its number (u16, now 1), the body format it takes (u16, now 1), the body's address |
| 0x100 | the bootcore's service header ([hw/uart-boot.md](hw/uart-boot.md) facts 29–31) |
| 0x110 | the entry; after it the reasons it can give, and the service hook |

The hook finds the boot key in EELITE by itself. A cable loader without the phone's key therefore gets in whatever the
body's state.

## The body's header

The body begins with the usual image header ([fw89img](../tools/fw89img/README.md)), made for 0xA0840000: entry, version,
git id, size, SHA-256. `tools/sgold/contract.py` adds, from the bytes the header leaves free:

| Offset | Contents |
|---|---|
| 0xE0 | `"BODY"`, the format of this header (u16, 1), the lowest Start number the body wants (u16, 1) |
| 0xFC | the sum the Start checks |
| last 16 bytes | the first half of the SHA-256 |

The SHA-256 counts its own field, the sum and the last 16 bytes as zeros. FW89's code starts at 0xA0840100.

## What it does at every start

It checks the two magics, the format, that the size is a multiple of 4 and in range, that the entry is an ARM address inside
the body, and the sum: over the header, the last 32 bytes of every sector and the last 32 of the body (`total = word +
total rotated left by 1`). That reads 1.7 KiB of a 5 MiB body. Then it jumps, with the bootcore's registers and
clocks as they were.

Flashers and FW89's updater write upwards and a sector at a time, so a cut leaves the header new and the end old, erased or
the stock's: the last 16 bytes, different in each build, don't match the sum. **It isn't a check of every byte:** the same
version written over itself and cut inside a sector whose last 32 bytes are erased anyway would pass.

**Without a good body** it says why on the serial line (115200, `FW89 Start 1: …, switching off`) and moves the PMIC
watchdog's pin every 0.1 s, too often, which switches the phone off: the stock does the same when its switch-off request
fails ([hw/watchdog.md](hw/watchdog.md) fact 18). The SCU's watchdog, which the boot ROM armed and nothing here
serves, starts the phone over after 3 s if that fails. Nothing appears on the display: a phone in this state is off again right
after the power key. The reasons:

| Message | Case |
|---|---|
| `no firmware at A0840000` | erased, the stock's code, or an FW89 from before the Start |
| `the firmware is incomplete` | a cut write |
| `this firmware needs a newer Start` | a body format this Start doesn't know |

The way out is always the same: write the firmware file by cable again.

## When a body wants a newer Start

- **The body can run but lacks something:** it asks for a higher number at 0xE6. The Start jumps anyway, and FW89 says so in
  its log (`start: …`) and in a notice at each start.
- **The body can't be started by it:** a new format at 0xE4. The Start refuses with the third message.

An `.upd89` holds a Start beside the body. The updater leaves a sector alone that is already what it should be, so normally only
the body is written; when the Start is another one, the update brings it.

## Changing the Start

`tools/sgold/contract.py` has the SHA-256 of the sector. The build and `scripts/check.sh lint` make it from
the source and stop when it differs, so that no edit or compiler changes it by accident. If a change is meant:

1. Raise `NUMBER` and the number in the message in `os/start/start.S`, and `START_NUMBER` in the contract. Raise `NEEDS_START`
   only if the body can't do without it, and the format only if an older Start must not jump.
2. Run `tools/sgold/start.py`, look at the difference (`arm-none-eabi-objdump`), and enter the hash it reports.
3. Run `tools.test_sgold_start` and the emulator tests below. Every phone has to get the new file by cable or `.upd89`;
   the only moment at which a cut leaves a phone without the service hook is the write of this sector.

## Tests

- `tools.test_sgold_start` (host): the hash guard, and the Start's own bytes under `qemu-arm`: good bodies, wrong headers, erased,
  stock and older bodies, writes cut at many places; the hook on good and damaged EELITEs.
- `test/emu/sgold_start_test.py`: the same states on whole flashes in the emulator, with the serial message, the switch-off
  and a keyless loader in each; a body that wants a newer Start; a new firmware file alone over an older one.
- `test/emu/bootsvc_test.py --board s66`: the hook through the bootcore, and its control without the header.
- `test/emu/sgold_update.py`: an update leaves the Start alone and one cut in the middle is refused at the next start.

Not tried on a phone. The emulator's window for the PMIC's pin is its own choice, so whether a real phone goes off this
early in the start is open; if not, it starts over every 3 s until the battery is taken out.
