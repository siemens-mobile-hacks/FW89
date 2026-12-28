# RAM boot

FW89 can run from a phone's SDRAM without being installed: it is loaded over the serial cable, or
from the memory card on two stock versions. This is the reference for that: building the payload,
loading it, how it differs from an installed image, what it may write and what prevents the rest,
and the tests. The way from here to an installation is in [install.md](install.md); the checklist
for a first run on a phone is [hardware-bringup.md](hardware-bringup.md).

**A RAM boot writes the phone's file system.** It mounts the stock's own volumes read-write as
`/data`, `/cache` and `/config`. Taking the battery out returns the phone to its stock firmware,
with the files FW89 wrote, renamed or removed as FW89 left them. **Take a fullflash backup before
the first RAM boot.** One more thing is written, on SGOLD2 phones: two calibration fields in the
EEPROM region EEFULL, as the stock firmware saves them ([below](#what-may-be-written);
[D38](decisions.md)).

## Building

```sh
python3 tools/fw89.py build --board s75 --ram --debug         # with the debug console
python3 tools/fw89.py build --board s75 --ram                 # release, no console commands
python3 tools/fw89.py build --board s75 --config bare --ram   # bare metal, no flash driver at all
```

| Output | What |
|---|---|
| `build/<board>-ram-debug/fw89-<board>.bin` | FW89, debug |
| `build/<board>-ram/fw89-<board>.bin` | FW89, release |
| `build/<board>-ram/fw89-bare.bin` | `os/bare`: banner, SDRAM test above the image, a heartbeat a second; after 20 it lets the PMIC switch the phone off |

SGOLD phones have a release payload only ([below](#sgold-phones)). A debug payload is 5 to 6 MB.

The `.bin` has an ARM branch at 0x00, the bsp's `PMB8876` header at 0x04 (load and start address
0xB0000000, board `siemens-<board>`), FW89's header fields at 0x40 with flags bit 2 (RAM-boot
image), the descriptor of the page CRC table at 0x84, the code from 0x100, and the table behind the
loaded bytes (`tools/ramboot/mkram.py`). `boot.sh` needs no address options.

## Loading over the cable

Preparation: charger unplugged, battery charged, phone switched off, cable in.

- **With the kit** ([development.md](development.md#the-hardware-kit)): `./el71.sh fw89`, `./s75.sh
  fw89`, `./s68.sh fw89` (or `fw89-cs2`), which use the [ram89 loader](#hardware-kit-serial-upload).
- **With the bsp's loader**, which needs `third_party/bsp` only:

  ```sh
  third_party/bsp/boot.sh -d /dev/ttyUSB0 --speed 115200 build/s75-ram-debug/fw89-s75.bin
  ```

  It prints the phone's output but sends no keys: once FW89 is up, press Ctrl-C and open a terminal
  at the same rate (`picocom --baud 115200 --noreset /dev/ttyUSB0`).

Then press the red key briefly. The boot ROM answers the host instead of starting the stock
firmware:

```
Waiting for BootROM...
Connected via BSL
CPU detected: PMB8876
Preloader ready
Loading payload: build/s75-ram/fw89-bare.bin [siemens-s75] -> 0xB0000000 (4860 bytes)
<------- cut here -------
FW89 3d5a8533 board=s75 hwid=400 cpu=208 sdram=16 ram-boot (flash read-only)
SDRAM OK 15
HB 1
```

Full FW89's banner ends in `os=nuttx ram-boot (FFS read-write)`, followed by the `flash:`,
`flash id:` and `imei:` lines ([The ID probe](#the-id-probe)) and
`data: /data /cache /config the phone's FFS, READ-WRITE: FW89 writes the phone's flash`.

### Speed

| Adapter | Rates |
|---|---|
| FTDI FT232R | 115200 always. 460800, 614400 and 921600 only with a 20 ms pause after `drain()` in the host library's `Preloader89.setSpeed()`. 1228800 gives a garbled console; 1,625,000, the bsp's default, can't be made |
| PL2303 | 1,625,000, exact for the phone (seen on the owner's EL71) |

Always pass `--speed` with an FT232R. Without the pause the end of the speed request is still
leaving the adapter when the host changes rate; the phone drops the broken request, stays at 115200
and never answers. The pause is a change to the host library, not in the bsp
([report](emu-gaps/2026-12-06-bsp-set-speed-unrecoverable.md)). The measurements are in
[hw/uart-boot.md](hw/uart-boot.md) facts 14–18. FW89 keeps its console at the rate of the load.

### Load times

`node tools/ramboot/loadtime.mjs PAYLOAD…` estimates a `boot.sh` load: the bytes after LZ4, the
preloader's bitwise CRC at 26 MHz and the USB turnaround. A 2.1 MB payload took about 30 s at 921600
on the owner's S75, and is estimated at 2.5 minutes at 115200. The preloader's CRC takes about 5.5 s
of each 2 MB whatever the rate. ram89's times on a cable haven't been recorded.

### When it doesn't load

| Sign | Meaning |
|---|---|
| nothing after `Waiting for BootROM...` | wrong port, cable not seated, or the key press came too early or late: battery out and in, try again |
| `Timeout, preloader is not responding.` after `CPU detected` | the speed switch was lost: battery out, use 115200 |
| the load stops with a timeout | use 115200 |
| `EBL code is denied by bootloader.` | the chip has the secure-boot fuse set; nothing ran. FW89 has no signed path. The revision doesn't tell: the owner's r17 EL71 isn't secure |
| handshake, then no answer from any loader | the installed firmware has no service hook ([install.md](install.md#5-when-fw89-doesnt-start)) |

What to watch once FW89 runs, and when to pull the battery, is in
[hardware-bringup.md](hardware-bringup.md).

## Hardware kit serial upload

The kit's `ram89` loader sends the same payload in fewer, larger blocks. `RAM89=0 ./el71.sh fw89`
uses the original 4 KiB transfer instead; the bare and probe commands always do.

The bsp's preloader sets up SDRAM and the speed, then loads a small second stage (`hal/ramboot`) at
0x00082000 in internal SRAM. That stage links the bsp's `loaders/flasher89/src/frame.c`, LZ4 decoder
and XXH32 and has no flash driver. **Never feed FW89 to stock flasher89's write command**: it
targets the flash and can't start a RAM image.

The host (`tools/ramboot/ram89.mjs`) checks the image header, length and SHA-256 before opening the
port. The receiver sends an empty OK with sequence zero when ready. Both ends use [flasher89
frames](../third_party/bsp/loaders/flasher89/src/frame.c) with two new commands; fields are
little-endian 32-bit words except the data bytes.

- `0x30` carries offset, decoded length, XXH32 of the decoded bytes and the block. Blocks start at
  multiples of 64 KiB, in order, at 0xB0000000 plus the offset, within the 16 MiB SDRAM. A shorter
  wire block means LZ4. The receiver verifies the decoded bytes in SDRAM and replies OK with the
  request's sequence. The host retries a damaged or missing reply up to four times; repeating the
  last block is safe.
- `0x31` carries the total length and a chained XXH32: starting with seed zero, each block's hash
  seeds the next. The receiver checks the RAM flag and length, reads back the whole image, and only
  on a match acknowledges and starts it at 0xB0000000. A rejection is an empty NAK with sequence
  zero. The host never retries the jump.

An EL71 debug image takes 121 requests and 5.4 MB on the wire, against 1921 and 6.0 MB for
`boot.sh`.

**Terminal input.** At 1,625,000 baud the phone's eight-byte receive FIFO fills in 49 µs, so the
kit's console spaces typed bytes by 4 ms and pauses 50 ms after Enter. CR, LF and CRLF each send one
CR; Ctrl-C or Ctrl-] cancels queued text. Uploads and piped input keep their timing.

**Damaged replies.** On a malformed boot reply or payload the kit prints up to 10 KiB of the
received bytes to stderr, with binary escaped as `\xNN`, before the error and a nonzero exit; it
stops after 250 ms without data or 2 s in total. A NUL after a complete line ends a test normally.

Both behaviours are patches to the kit's bsp copy (`tools/ramboot/bsp-console-pacing.patch`, then
`bsp-boot-diagnostics.patch`); a loader refresh leaves them in place. Check them without a phone
with `python3 tools/ramboot/check_console.py --kit KIT` and `check_replies.py --kit KIT`.

## From the memory card (S75 v47, EL71 v45)

A `.vkp` patch for those two stock versions (in the kit's `vkp/`, not in this repository) loads
`fw89.img` from the card's root when the stock creates its startup CSM, switches the lights off with
the stock's own steps and hands over in the state the bsp's preloader leaves: 26 MHz, USART0 at
115200, flash in async reads, SDRAM at 0xB0000000. Without the file, or with another phone's image,
the stock starts as usual. The boot itself writes nothing to the flash; applying the patch does,
like any patch.

The stock leaves USART0's autobaud detection on, which `hal_usart0_init()` clears
([hw/usart.md](hw/usart.md) fact 7). The hand-over order is in [hw/w2182.md](hw/w2182.md) fact 50
(S75) and [hw/board-el71.md](hw/board-el71.md) facts 113 and 114 (EL71).

`test/emu/sdboot_test.py --board s75|el71 --flash PATCHED [--card fw89|nofile|none]` tests it. It
isn't in `check.sh`, because it needs the patched stock flash (`vkp/build.py apply VKP STOCK OUT` in
the kit, with the stock's `.esn` sidecar copied next to it).

## Image check

FW89 checks that the image in SDRAM is the one that was built, before it runs more than its first
steps. That separates a bad load from a bug.

**The table** (`tools/ramboot/imgcrc.py`, `hal/src/boot/imgcheck.h`). `mkram.py` appends it and puts
its descriptor at 0x84: magic `ICRC`, the table's offset (= the bytes covered), the page count, the
page and block shifts (12, 8) and the number of copies (2; 0 means one). It holds the CRC-32 of
every 4 KiB page, the low 16 bits of the CRC-32 of every 256-byte block, and its own CRC-32. It is
written twice, so one damaged copy doesn't hide the rest. Page 0 is computed with the SHA-256 field
(0x64–0x83) zeroed. The image size at 0x5C includes both copies. An image whose slot at 0x84 is
erased isn't checked; any other invalid descriptor counts as damage.

**When** (`hal/src/boot/imgcheck.c`, from `hal_boot_early()`):

- **check a**: right after the window move, before anything in SDRAM is written, at the loader's 26
  MHz and baud rate. It catches a bad load and anything that wrote into the image before FW89
  started.
- **check b**: after the clock switch to 208 MHz and the DMA stop
  ([hw/boot-handover.md](hw/boot-handover.md) fact 28). Passing a and failing b means something
  wrote in between: a DMA channel the stock left running, or SDRAM lost in the clock switch's
  self-refresh.

```
imgcheck: a ok, 1472 pages (6027488 bytes) in 961437 us at 26 MHz
imgcheck: b ok, 1472 pages (6027488 bytes) in 120159 us at 208 MHz
```

(EL71 debug in the emulator.) PM_WADOG is served between pages.

**A damaged image** gives a report, then FW89 toggles PM_WADOG too fast so the PMIC switches the
phone off. The banner never comes and nothing is powered up. If only one table copy is damaged, the
check uses the other and FW89 starts.

```
imgcheck: a FAIL: 1 of 1688 pages (6912960 bytes) in 1115088 us at 26 MHz differ
imgcheck: a bad pages: +00200000-00200fff
imgcheck: a bad 256-byte blocks by offset in 64 KiB: +0000-0fff 1
imgcheck: a page +00200000 crc c71c0011 want 1bb2c7bb from a850d000: blocks ffff zeros
imgcheck: a stopped: FW89's image in RAM is damaged; switching the phone off
```

| Line | Contents |
|---|---|
| `table copy N damaged`, `both page CRC tables are damaged`, `table copies differ at` | with both damaged, a page passes if either copy's entry matches |
| `bad pages` | ranges, 48 at most |
| `bad 256-byte blocks by offset in 64 KiB` | a loader fault shows as one offset that comes back: the current card patch reads at most 32 KiB at a time, older ones 64 KiB |
| `page +X` | one line per bad page, the first 128: its CRC and the table's; `from`, the SDRAM page the card patch read it into (the patch's list at SDRAM + 0xFFA000); the bad blocks as a mask; and what they hold: `zeros`, `all ff`, `a copy of page +X`, or `data` with four words and how many look like pointers into SDRAM or the stock's heap window (0xAC000000–0xADFFFFFF). The first two `data` pages dump 64 words |

The check runs from the image it checks, so the linker script puts it and all it calls first, right
after the header; `test/emu/imgcheck_test.py` checks that in the ELF.

**Reading a report** on the PC, with the image the phone loaded:

```sh
python3 tools/ramboot/imgcrc.py explain fw89.img el71-card.log   # each bad page, first wrong word
python3 tools/ramboot/imgcrc.py check fw89.img                   # the file itself
```

| Report | Points to |
|---|---|
| check a, whole pages `zeros` or `all ff`, or 512-byte runs at sector boundaries | the card read |
| check a, `+fe00-ffff` in every 64 KiB, `blocks c000` | an old card-boot patch together with Evgr's patch 10541 on an SDHC card ([boot-handover.md](hw/boot-handover.md) fact 36): use the current patch |
| the same `from` pages in two runs | a fault tied to SDRAM pages, not to the file |
| check a, `a copy of page +X` | the card patch's page move |
| check a, a few blocks with words that aren't FW89's | a stock DMA before the hand-over |
| check a passes, check b fails | a write between the checks (fact 28), or SDRAM lost in self-refresh |
| both pass, FW89 still crashes | not the image |

Tests: `test/host/hal/test_imgcheck.c`, `PageCrcs` in `test/host/tools/test_ramboot.py`, and
`test/emu/imgcheck_test.py --board B` (zeroed page, swapped page, a write between the checks;
`--card PATCHED` for the card).

## What is different from a flash image

| | Flash image | RAM-boot image |
|---|---|---|
| Linked at | 0xA0080000 (XIP), RAM at 0xA8000000 | everything at 0xA8000000; loaded at 0xB0000000 and moved there by `head.S` |
| Start | stock bootcore | boot ROM, bsp preloader ([hw/uart-boot.md](hw/uart-boot.md)) |
| SDRAM | FW89 programs it | the preloader's settings kept, window moved from SRAM |
| Clock switch to 208 MHz | from SRAM | from SRAM with SDRAM in self-refresh, EBU_CON kept |
| Flash chip selects | burst mode, read configuration written | asynchronous stock timing, write-protected; CS4 as CS0's alias. On the EL71 and S68 CS2 is mapped at 0xA2000000 when there is a second 32 MiB die ([The ID probe](#the-id-probe)) |
| PMIC watchdog pin | driven low then high | level kept, first toggle 1 s later |
| Console | 115200 | the loader's rate, measured from USART0 |
| `/data`, `/cache`, `/config` | the stock's volumes or one FW89 disk ([storage.md](storage.md)) | the stock's volumes; nothing is formatted, a volume that can't be read mounts read-only |
| Installed packages, Erase drives, USB storage | yes | no |
| Java, FFmpeg's video formats | packages | not in the image: opening `j2me.pkg89` or `ffmpeg.pkg89` runs it until the restart ([apps-store.md](apps-store.md#without-installing)). The S66's RAM image has no room for Java |
| Crash report | kept over the power-off | lost ([logs.md](logs.md)) |
| Card image paging | no | when the card holds the same image ([Demand paging](#demand-paging)) |
| PMIC | every value FW89 needs | only the stock's values ([PMIC allow-list](#pmic-allow-list)) |
| Charging | yes | never |
| Backlight, volume at start | level 5, step 10 of 12 | level 1 (PWM 0x08), volume 10 of 20 |
| `fw89 rww` | yes | no: a RAM boot's code isn't in flash |
| Fonts | every range, CJK included | no kana, kanji or Hangul (the `flash_only` ranges of `tools/fonts/fonts.toml`) |

The radio and SIM behave as in a flash image. The DSP stream, audio script, MIDI bank, temperature
table and SRT tones come with the payload, taken at build time from `FW89_FULLFLASH_<B>` (or
`FW89_AUDIO_<B>`) and checked against accepted hashes. The phone's firmware is never searched for
them, so any stock version, patched or not, works underneath. A build without them fails
([D124](decisions.md)).

## Demand paging

The cable payload and the card's `fw89.img` are the same file. When the card holds the running
image, the optional libraries' memory goes back to the heap and their pages are loaded from the card
on demand; otherwise everything stays in RAM. The S68 has no card. **Keep the card in while
paging:** after a removal the next uncached access stops the phone unless the same image is mounted
again first. `fw89 paging` prints the state. The design is in [paging.md](paging.md).

## Writing the FFS

The FFS is written on the three kinds of flash FW89's driver knows: Intel (CFI 0001), ST (0200: the
EL71 and S68) and AMD (0002: the Spansion pair in the owner's S75,
[hw/nor-flash.md](hw/nor-flash.md) facts 27–36). On any other chip the volumes mount read-only and
no command reaches the chip (`data: probe no CFI flash: the FFS mounts READ-ONLY`). The driver,
repairs and formats are in [storage.md](storage.md).

### What may be written

The erase blocks of the board file's `[[stock_ffs]]` volumes, which boardgen checks:

| Board | FFS_0 `/data` | FFS_1 `/cache` | FFS_2 `/config` |
|---|---|---|---|
| EL71 | 0xA2840000, 71 × 256 KiB | 0xA3A00000, 20 × 256 KiB | 0xA2040000, 32 × 256 KiB |
| S68 | 0xA21C0000, 107 × 256 KiB | 0xA3C80000, 10 × 256 KiB | 0xA1C00000, 23 × 256 KiB |
| S75 | 0xA1C00000, 222 × 128 KiB | 0xA37C0000, 16 × 128 KiB | 0xA39C0000, 46 × 128 KiB |

And, as in an installed image, two fields of EEFULL, which layer 1 saves the way the stock does
([D130, D132, D137](decisions.md), [hw/eefull-write.md](hw/eefull-write.md)):

| EEFULL block | Field | Phones |
|---|---|---|
| 5439 | the AFC learning's sums, 16 bytes at +0x34 | EL71, E71, S68, C81, S75 |
| 5436 | the RF chip's sub-range, 2 bytes at +0x12 | E71 |

Each save appends a new copy of the block and marks the old one obsolete. EEFULL is never erased,
and `l1hw_cal_eefull_write()` refuses every other block and field. So after a RAM boot EEFULL may
differ from the backup in these records. SGOLD images write nothing there.

What keeps everything else from being written:

1. **Range check.** `hal_cfi_writable()` accepts the volumes above and the EEFULL window, which is
   open only during such a save and covers only the new record and the old copy's state. Every
   driver entry that unlocks, locks, programs, erases, suspends or resumes returns
   `HAL_CFI_ERR_REFUSED` outside them before it sends anything, and `flashmap_check` panics on such
   an address.
2. **One store routine.** `hal_cfi_put()` (`hal/src/cfi/cfi_bus.c`) is the only code that stores to
   the flash. Outside those ranges it lets an Intel/ST chip have only the read commands. On an AMD
   chip it passes only the cycles of the ID, program, erase and reset sequences
   (`cfi_amd_allowed()`), with every program word and sector erase inside those ranges; anything
   else (protection, lock register, configuration, Secured Silicon, chip erase, unlock bypass,
   suspend) panics before the bus sees it.
3. **EBU.** Every flash chip select keeps its write protection (BUSCON bit 31); only `hal_cfi_put`
   lifts it, for one store with interrupts masked, on CS4 or CS2.
4. **MMU.** BCORE, EELITE, the firmware and the apps area are mapped read-only.
5. **Link-time check.** `tools/ramboot/check_flash_writes.py` fails the build unless the store
   routine calls those checks before its one store, and if any other code could write the flash:
   other flash writers, the crash log's writer and stock code are refused by name, and no other
   source may name an EBU window register.
6. **A test on the phone.** `fw89 flash-refuse` asks the driver to program 0xFFFF words, which
   change nothing even if accepted, at the start of every region and around each volume's ends, and
   prints `flash-refuse: OK <n>` when every one was refused.

**Reading while writing.** The volumes' reads share a lock with their programs and erases
(`fw89_data.c`). A volume that shares a read-while-write partition with a region FW89 reads
otherwise is mounted read-only (`data: FFS_<n> shares a flash partition with <region>: read-only`);
none does on the three boards. An erase takes about 1 s (at most about 4 s by the Intel/ST tables, 8
s by the Spansion's) and is waited for in 1 ms sleeps, so the watchdog's clients keep running.

**On the Spansion part** every sector also has protection bits. FW89 clears only the volatile DYBs
of the stock FFS sectors, at mount ([hw/s75-flash-boot.md](hw/s75-flash-boot.md)). If any sector
stays protected, the whole volume stays read-only.

**A refused write gives back its space.** A file whose write or close fails is listed with what the
flash took, or not at all, and removing it frees everything. Removing always finds room, because
every write leaves a gap for the directory record a deletion writes.

### The ID probe

The only flash commands besides the NOR driver's are this probe's and the IMEI's OTP read (below).
Once at boot, from SRAM with IRQ and FIQ masked and before anything else reads the flash,
`hal/src/boot/flash_id.S` reads each die's identification as the stock does
([hw/nor-flash.md](hw/nor-flash.md) facts 22–26):

1. CS0 is disabled; CS4 maps CS0's die at 0xA0000000 (64 MiB, BUSCON 0x80520637, BUSAP 0xFFFFFFFF),
   with BUSCON4's WRITE bit cleared.
2. 0x98 (CFI Query) at 0xA0000AAA; the query words 0x10–0x14 and 0x27 are read; 0xFF (Read Array).
3. Only if they say "QRY" and command set 0001, 0003 or 0200: 0x90 (Read Identifier) at 0xA0000000,
   the manufacturer and device words, 0xFF. For command set 0002: 0xAA at 0xA0000AAA, 0x55 at
   0xA0000554, 0x90 at 0xA0000AAA, the words 0x00, 0x01 and 0x0E, then 0xF0 (Reset).
4. WRITE set again, interrupts restored, CS4 cleared.
5. The same for CS2's die through CS6 at 0x90000000, and, if there is one, for a die on CS3.

The CFI sizes then decide CS2 on the EL71 and S68: CS0 64 MiB → one window; CS0 32 MiB and a 32 MiB
die on CS2 → CS2 at 0xA2000000; CS0 32 MiB and nothing on CS2 → one 64 MiB window; anything else →
by comparing reads of the two halves ([hw/board-s68.md](hw/board-s68.md) facts 80–82).

```
flash: cs0 64 MiB by id (e59f00f8 50ee26e1 00000000)
flash id: cs0 0020:8819 cfi 0200 64 MiB, cs2 none
imei: <15 digits> (otp pr1, cfi 0200)
```

`by id`, `by reads` or `by board` (the S75, always two chips); the words are the first read at +0,
at +32 MiB and on CS2. An AMD die shows a second device word (`0001:227e:2230`, the owner's S75).
The IMEI is read from CS0's OTP right after ([hw/imei.md](hw/imei.md)), or the line is
`imei: unknown (<why>; ...)`. That read (`hal/src/boot/flash_otp.S`) sends only CFI Query and Read
Array to an Intel or ST die, and to an AMD die only the entry to and exit from its Secured Silicon
sector. `check_flash_writes.py` checks both routines' commands in the linked image.

## PMIC allow-list

In RAM-boot images `hal/i2c` checks every write to the PMIC against `hal/src/pmic/pmic_allow.c` and
refuses anything else with `pmic: refused 0x<reg> = 0x<value> (not a stock write)` and -EPERM. The
list holds only registers FW89 writes, with values the stock writes on the same phone
([hw/pmic-stock-writes.md](hw/pmic-stock-writes.md)). Reads are never refused.

- Four registers and the start values depend on the PMIC's identification (SUPPLY_ENABLE_1,
  SUPPLY_CONTROL_1, RF_VOLTAGE, LIGHT_CONTROL): their values come from the stock's code for each type
  ([hw/pmic.md](hw/pmic.md) facts 24–36, `hal/src/pmic/pmic_type.c`). If the identification can't be
  read, every write is refused.
- The audio-routing script's writes pass by a flag, only for registers 0x40–0x5C
  (`hal_pmic_script_write()`): the script is the stock's own source of those values.

**Refused on purpose:**

| Write | Why |
|---|---|
| CHARGE_CONTROL (0x10) | a RAM boot never touches charging |
| POWER (0x0E) = 0x14 on the S75 | its stock never writes it; its switch-off ends with the fast watchdog toggles ([hw/pmic.md](hw/pmic.md) fact 14) |
| LIGHT_ENABLE 05 and LIGHT_CONTROL 3E on the S75 | they start VBOOST, which also feeds **the camera flash LED**. Allowed only after `hal_w2182_hold_flash_off()` has read back the LED's enable (the W2182's GPIO3) as an output driven low. Without that the owner's S75 lit the flash LED steadily ([hw/board-s75.md](hw/board-s75.md) facts 45–47) |

If the W2182 doesn't answer, it is powered down again,
`w2182: flash LED not held off (…): powered down, no backlight` and
`dif: no display without the W2182` are logged, and the display and UI don't start
(`fw89_main: ui -19`); the console keeps working.

## What can still change the phone's state

- **An update the user installs** from an `.upd89` file replaces the firmware in the flash, the
  stock's included. The prompt says so ([updates.md](updates.md)).

| What | Why it's safe or how it's prevented |
|---|---|
| EEFULL (SGOLD2) | **two calibration fields may be written**, as the stock saves them ([above](#what-may-be-written)) |
| The rest of the flash | not written: the layers above |
| FFS | **written**; take a backup first |
| PMIC registers | only stock values, all volatile |
| Charging | never touched; keep the charger unplugged, because the PMIC charges by itself |
| Memory card | read and written as in a flash image |
| Clock | FW89 doesn't set it at start; `fw89 time set` and the UI's clock setting do |
| Battery | a long session discharges it; the PMIC's undervoltage cut-off works as with the stock |
| Speaker, backlight | start low; their maxima are the stock's |
| Flash and slider LEDs (EL71) | their pins (GPIO 63, 112, 17) are put at rest before the boost can start ([hw/board-el71.md](hw/board-el71.md) facts 63, 64) |
| Flash LED (S75) | the W2182 gate above |
| SIM and radio | **transmitting**: network and SIM learn of the session as of the stock's |
| Serial switch (SERIAL_EN) | left as the boot ROM had it |
| A hang | the PMIC watchdog switches the phone off; take the battery out if it doesn't |

## SIM and radio

Layer 1 and the stack start as in a flash image, with the radio's rails at the stock's values, and
**transmit**: the phone registers, takes calls and SMS and attaches GPRS. The start refuses to
transmit without the phone's own IMEI or transmit calibration (`telephony: transmit refused (...)`);
the phone then camps in limited service and refuses calls.

- For a receive-only session, type `fw89 radio tx off` in a debug build and restart: it counts from
  the next start.
- `fw89 radio off` stops layer 1 at once, `fw89 radio on` starts it again; the stack finds the cell
  within about half a minute.

The calibration is described in [gsm.md](gsm.md#radio-and-calibration).

## Ending a session

- **Full FW89:** Switch off in the Phone menu, or `fw89 poweroff`: DSP down, SUPPLY_ENABLE_1 = 0x0D,
  backlight off, PM_CHARGE_UC low, POWER = 0x14 (not on the S75), then watchdog toggles every 112.5
  ms, below the window's minimum, as the stock does.
- **Restart** (Phone menu or `fw89 restart`) resets the phone through the SCU as the stock does
  ([hw/watchdog.md](hw/watchdog.md) facts 24–31), and the phone starts from flash: the cable load
  isn't repeated, the card patch loads `fw89.img` again. Send nothing to the phone meanwhile. The
  host's console ends with "unexpected completion byte" or normally; both are harmless. The EL71
  switches off instead if the PMIC can't confirm that the shared boost is off. An [EL71 restart
  failure](hw/watchdog.md#restarts-on-physical-phones) is open.
- **Bare payload:** after `HB 20` it stops serving the PMIC watchdog, and the phone goes off within
  about 3 s ([hw/watchdog.md](hw/watchdog.md) facts 10, 11, 21).
  `FW89_BARE_HEARTBEATS=N os/bare/build.sh --ram <board>` changes the count; 0 serves forever.
- Otherwise take the battery out.

## SGOLD phones

`python3 tools/fw89.py build --board sgold-132x176 --ram` makes
`build/sgold-132x176-ram/fw89-s66.bin` (`s66/fw89-s66-app.bin` in the kit), a release payload with
the reduced set of apps and services listed in [sgold-parity.md](sgold-parity.md).
It starts on every SGOLD phone FW89 has a board for, and stops on others. The loader measures the
SDRAM: with 8 MiB it leaves CS1 = A8000041 and SDRMCON = 0087CFFF plus the column width, with 16 MiB
A8000031 and 00C7CFFF. `hal_s66_ram_ready()` prints and checks the board, the chip, the loader's clocks,
that the memory is the board's, and the flash's window, and stops with `unexpected cable clock or memory
layout` before anything is changed.

- The stock's volumes are written where the flash is one FW89 can write
  ([hw/sgold-flash.md](hw/sgold-flash.md)), and nothing else of it. Elsewhere they are read-only. The
  whole flash is mapped read-only until the storage has found where this phone's stock keeps them
  (`memprot_flash_data()`), and the NOR guard opens the same sectors, so a store anywhere else faults.
- Not proven on a phone: any cable start but the S66's. The register line `S66 hwid=… cs1=…` of the
  console is what to send when it stops.
- A phone that already has FW89's own disk gets no mounts, and Erase drives is refused.

## Emulator tests

| Test | What it checks |
|---|---|
| `test/emu/ramboot_test.py --board el71\|s75\|s68` | loads both payloads through `boot.sh` on a copy of the fullflash: display, keys, sound, card, clock, radio, OBEX, a full `/data`; every PMIC write is a stock one, the flash LED stays off, `flash-refuse` refuses; every erase, program and unlock lies in the FFS volumes and the flash differs only there |
| `… --card mmc` | the same with an MMC card |
| `test/emu/ramboot_stock_test.py --board el71\|e71\|s75\|s68\|c81` | stock firmware finds the RAM boot's files over OBEX after a full disk and a power cut in mid-write (skipped without node-sie-ffs) |
| `test/emu/sgold_storage.py --ram --board PHONE` | on any SGOLD phone, write a file to each stock volume, read and delete it after a restart, then restart again to verify removal. The flash differs only inside those volumes. |
| `test/emu/imgcheck_test.py`, `test/emu/sdboot_test.py` | above |
| `test/host/tools/test_ramboot.py` | payload layout, CRC table, PMIC list, stock volume geometry and the link-time check |

They load at 1,625,000 baud (the S66's at 921600). `boot.sh -d build/run/<name>/serial.pty` loads an
instance started with `emu.py start … --rw --serial --wait-serial`.

### Ballast

The test gets the location and block order of `FFS_0` from the board's `[[stock_ffs]]` entry.
Filling `/data` through the phone costs host time by the megabyte. `--ballast KIB` (both `ramboot`
tests) fills the volume on the host first (`test/emu/sieffs_fill.c`, 64 KiB files under
`/fw89-fill`) until KIB are free, leaving the phone's files alone; the test then writes the rest and
its checks don't change. `check.sh` uses 300 KiB, and 2048 KiB for `ramboot-stock`, whose own files
take about 1.6 MB. A larger margin only adds time: the S75's full-disk push took 614 s with 300 KiB,
1221 s with 1024 KiB and 2171 s without.
