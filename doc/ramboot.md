# RAM boot

FW89 runs on a phone without being flashed: the boot ROM and BSP preloader start
the [kit serial upload](#hardware-kit-serial-upload) or the original `boot.sh` path (D38, T7.5).
The image programs and erases the phone's own file system volumes (FFS_0, FFS_1 and FFS_2, which
it mounts read-write as `/data`, `/cache` and `/config`) and nothing else of the flash ("Writing
the FFS" below, D38 amended 2026-12-11). Taking the battery out returns the phone to its stock
firmware, **with the files FW89 wrote, renamed or removed as FW89 left them**: the stock firmware
sees them. Take a fullflash backup before the first RAM boot that writes. Every first hardware
test runs this way. The bare payload (`--config bare`) has no flash driver at all.

The [S66 NuttX shell](spikes/sgold-bare.md#s66-nuttx-shell) is an emulator-only bring-up
target. Its only filesystem mount is procfs. Neither the bare diagnostic nor the S66
shell links a NOR driver.

## Building

```sh
python3 tools/fw89.py build --board s75 --ram --debug   # full FW89 with the debug console
python3 tools/fw89.py build --board s75 --ram           # release (no console commands)
python3 tools/fw89.py build --board s75 --config bare --ram   # the bare-metal first light
```

| Output | What |
|---|---|
| `build/<board>-ram-debug/fw89-<board>.bin` | full FW89, debug build (NuttX config `fw89-ram-debug`) |
| `build/<board>-ram/fw89-<board>.bin` | full FW89, release build (`fw89-ram`) |
| `build/<board>-ram/fw89-bare.bin` | `os/bare`'s first light: banner, SDRAM test above the image, 1 s heartbeats; after 20 it stops serving the PMIC watchdog ("Ending a session") |

The `.bin` is the payload for `boot.sh`: an ARM branch at 0x00, the bsp's `PMB8876` header at 0x04
(load and start address 0xB0000000, board `siemens-<board>`), FW89's header fields at 0x40 with
flags bit 2 (RAM-boot image), in the flash map's place at 0x84 the descriptor of the page CRC
table, the code from 0x100, and the table after the loaded bytes, inside the header's image size
(`tools/ramboot/mkram.py`; "Image check" below). `boot.sh` needs no address options. Sizes at the
time of writing (2026-12-11, debug, table included): EL71 6.08 MB, S75 5.45 MB, S68 5.44 MB; bare
13 KB.

## Image check

FW89 checks that the image in SDRAM is the one that was built, before it runs any of it beyond
its first steps. The owner's EL71 card boot of f0f2ed1 took a data abort because a word of
FW89's own code read 0 (`lib_get_tempbuffer`'s literal at 0xA82EFE50); the cable boot of the
same image ran. This check says whether the image was damaged and how, on every board and in
both the cable and the card boot.

**The table** (`tools/ramboot/imgcrc.py`, `hal/src/boot/imgcheck.h`). mkram appends it after the
loaded bytes and puts its descriptor at 0x84: magic `ICRC`, the table's offset (= the bytes the
pages cover), the page count, the page and block shifts (12, 8). The table holds the CRC-32
(zlib's) of every 4 KiB page, the low 16 bits of the CRC-32 of every 256-byte block of each page,
and the CRC-32 of the table itself; about 0.9 % of the image (59 KB on the EL71). **The table is
written twice**, back to back (the descriptor's last halfword, 2, says so; 0 means one copy, as in
images before 2026-12-12), so that one damaged copy can't hide the rest: the owner's run of
2026-12-11 stopped at "the page CRC table is damaged" and said nothing about the pages. Page 0
and its first block are computed with the SHA-256 field (0x64-0x83) zeroed, as the SHA-256 is.
The image size at 0x5C includes both copies, so boot.sh sends them and the card-boot patch reads
them (its stage1 checks that the size equals the file's). An image without a table (its slot at
0x84 erased) is not checked; any other value there that isn't a valid descriptor counts as
damage.

**When** (`hal/src/boot/imgcheck.c`, called from `hal_boot_early()`):

- **check a**: first thing after the window move, before anything in SDRAM is written (.data and
  .bss are untouched; only SRAM and registers are written before it: the SCU watchdog off, the STM
  at 1 MHz, PM_WADOG taken over and served during the check, USART0's autobaud off) and before the
  clock switch: at the loader's 26 MHz, USART0 as the loader left it (115200 after a card boot,
  `--speed` after boot.sh). It catches a bad card read, a page the card patch moved wrong, and
  anything that wrote into the image before FW89 started;
- **check b**: after the clock switch to 208 MHz and the DMA stop (boot-handover.md fact 28),
  USART0 set up for the console rate first. Passing a and failing b means something wrote into
  the image in between: a DMA channel the stock left running, or the SDRAM through the clock
  switch's self-refresh.

Both print one line, in the emulator (2026-12-11):

```
imgcheck: a ok, 1472 pages (6027488 bytes) in 961437 us at 26 MHz
imgcheck: b ok, 1472 pages (6027488 bytes) in 120159 us at 208 MHz
```

(EL71 debug; S75 1320 pages, 875 ms and 109 ms.) The emulator's time is not cycle-accurate. The
CRC loop is 13 instructions per word with the slicing tables (4 KiB) in SRAM and the SDRAM read
uncached; at the ARM926's roughly 1.3-1.5 cycles per instruction plus SDRAM latency that is about
4-5 cycles per byte, so on the phone check a should take about 1 s for 6 MB at 26 MHz, check b an
eighth of that. PM_WADOG is served between pages, the SCU watchdog is off, so a slower phone only
starts later.

**A damaged image** gives a report and FW89 stops: it prints everything, flushes and switches
the phone off as `fw89 poweroff`'s fallback does (PM_WADOG toggled too fast,
`hal_pmic_wdt_force_off()`), without powering anything up; the backlight stays as the loader left
it (off after a card boot). The banner never comes. For example, the owner's EL71 card boot of
2026-12-11 as the emulator gives it with this check (FW89 `doc/hw/boot-handover.md` fact 36; the
copies' damage lies in their own pages, which no page CRC covers):

```
imgcheck: a FAIL: both page CRC tables are damaged: +00697bc0 crc 7cf2ea38 want 600b08c4, +006a6924 crc f264eb31 want 600b08c4; a page passes if either copy's entry matches
imgcheck: a table copies differ at (copy 1 / copy 2) +0069fe00-0069ffff / +006aeb64 +006a109c-006a129b / +006afe00
imgcheck: a FAIL: 105 of 1688 pages (6912960 bytes) in 1145853 us at 26 MHz differ
imgcheck: a bad pages: +0000f000-0000ffff +0001f000-0001ffff +0002f000-0002ffff … (6 per line)
imgcheck: a bad 256-byte blocks by offset in 64 KiB: +fe00-ffff 105
imgcheck: a page +0000f000 crc 56ef302b want 5e3428f2: blocks c000 zeros
… (one line per bad page)
imgcheck: a stopped: FW89's image in RAM is damaged; switching the phone off
```

and with one page zeroed in the file, loaded by the card-boot patch of 2026-12-12, which leaves
its page list:

```
imgcheck: a FAIL: 1 of 1688 pages (6912960 bytes) in 1115088 us at 26 MHz differ
imgcheck: a bad pages: +00200000-00200fff
imgcheck: a bad 256-byte blocks by offset in 64 KiB: +0000-0fff 1
imgcheck: a page +00200000 crc c71c0011 want 1bb2c7bb from a850d000: blocks ffff zeros
imgcheck: a stopped: FW89's image in RAM is damaged; switching the phone off
```

- the table lines, only when a copy is damaged: `table copy N damaged: +offset crc … want …;
  copy M used` (the check goes on with the good copy and **FW89 starts** if every page matches:
  the image is the one built), or `FAIL: both page CRC tables are damaged` (every page is still
  checked: it passes if either copy's entry matches), and where the copies differ;
  `FAIL: the page CRC table at +… is damaged` for a one-copy image; `the header's page CRC
  descriptor is damaged (…)` when there is no table to read;
- the summary line: which check, how many pages differ;
- the map: the bad pages as ranges (48 ranges at most), and how many bad 256-byte blocks lie at
  each offset inside 64 KiB (the card-boot patch reads the file in 64 KiB chunks and the card in
  512-byte sectors, so a loader fault shows as one offset that comes back);
- one line per bad page (the first 128; then `… more bad pages, the last +…`): its offset in the
  image (SDRAM address = 0xA8000000 + offset), its CRC and the table's, `from` the SDRAM page the
  card-boot patch read it into (when the patch left its page list at SDRAM + 0xFFA000, FW89-hw
  vkp of 2026-12-12 on), the bad 256-byte blocks as a mask (bit b = block +b×256), and what they
  hold: `zeros`, `all ff`, `a copy of page +X` (the whole page has page X's CRC: a page move put
  the wrong page there), or `data` with the first four words of the first bad block and how many
  of the bad blocks' words look like pointers into SDRAM (0xA8xxxxxx) or the stock's heap window
  (0xAC000000-0xADFFFFFF); the first two `data` pages also dump their first bad block (64 words).

Cost: nothing more when the image is good (one table CRC, as before). A damaged image adds one
more pass over the pages for the map (about as long as the check itself) and about 1 s of console
output for 128 lines at 115200 baud.

The check runs from the image it checks. So that damage elsewhere can't stop the report, the
linker script puts `hal_boot_early()`, the check and everything they call (the console, the
watchdog, the clock and timer readers, `hal_irq_save()`, `memset`, libgcc's division) first,
right after the header: on the EL71 they end before +0x2A80. `test/emu/imgcheck_test.py` checks
that from the ELF. (Before 2026-12-12 they lay wherever the link put them, and with the
card-boot patch's 64 KiB holes the report could hang after its first line.)

**Reading a report** on the PC, with the image the phone loaded:

```sh
python3 tools/ramboot/imgcrc.py explain fw89.img el71-card.log
python3 tools/ramboot/imgcrc.py check fw89.img        # the file itself, on the host
```

`explain` lists each bad page (with the SDRAM page it was read into and what it holds) and,
from the dumped words, the first word that differs from the file, with both values.

| Report | Points to |
|---|---|
| check a, whole pages `zeros` or `all ff`, or 512-byte runs of blocks at sector boundaries | the card read (the stock's driver, the SDHC patch) |
| check a, `+fe00-ffff` in every 64 KiB, `blocks c000` | the card-boot patch of 2026-12-11 with Evgr's 10541 on an SDHC card (boot-handover.md fact 36): use the patch of 2026-12-12 |
| the same `from` pages in two runs | a fault tied to SDRAM pages, not to the file |
| check a, `a copy of page +X` | the card patch's page move (stage2's permutation cycles) |
| check a, a few blocks of a page with words that aren't FW89's | a stock DMA before the hand-over, or a stock write into the chunks |
| check a passes, check b fails | a write between the two checks: a DMA channel resumed by FW89's clock set-up (fact 28), or SDRAM lost in self-refresh |
| both pass, FW89 still crashes | not the image: something else (registers, timing) |

Tests: `test/host/hal/test_imgcheck.c` (the CRC at every alignment, each kind of damage, the
table and descriptor checks), `test/host/tools/test_ramboot.py` `PageCrcs` (mkram's table against
the C check compiled for the host, `explain`), and `test/emu/imgcheck_test.py --board B`
(check.sh's `imgcheck`): a good payload, one page zeroed, one page replaced by another, and 512
bytes written at 0xA825B620 through the emulator's gdb stub between the checks (check b), each
through boot.sh; `--card PATCHED` does the good and zeroed cases from the card.
`ramboot_test.py` and `sdboot_test.py` require both `ok` lines.

## What is different from a flash image

| | Flash image | RAM-boot image |
|---|---|---|
| Linked at | 0xA0080000 (XIP), RAM at 0xA8000000 | everything at 0xA8000000; loaded at 0xB0000000 and moved there by head.S |
| Start | stock bootcore | boot ROM, bsp preloader (SDRAM set up, 26 MHz, [hw/uart-boot.md](hw/uart-boot.md)) |
| SDRAM | FW89 programs it | preloader's settings kept; window moved 0xB0000000 → 0xA8000000 from SRAM |
| Clock switch to 104 MHz, then 208 MHz | from SRAM | from SRAM with SDRAM in self-refresh, EBU_CON kept |
| Flash chip selects | burst mode, read configuration written | asynchronous stock timing, **write-protected** (BUSCON WRITE), CS4 as CS0's asynchronous alias; flash commands: the read-only ID probe's ("The ID probe", below), then the NOR driver's to the stock FFS volumes only, each store with its window's write protection lifted for that store ("Writing the FFS", below); on the EL71 and S68 CS2 is mapped at 0xA2000000 when the IDs show a 32 MiB die on CS0 and one on CS2, or, without an ID answer, when CS0's upper 32 MiB repeats the lower ([hw/board-s68.md](hw/board-s68.md) facts 80–82) |
| MMU | data region uncached read/write | the same: BCORE to apps read-only, the data region (the FFS volumes lie in it) uncached read/write |
| PMIC watchdog | pin driven low then high | pin level kept, first toggle 1 s later ([hw/uart-boot.md](hw/uart-boot.md) fact 13) |
| Console | 115200 | the rate `boot.sh --speed` set, measured from USART0 before the clock switch |
| `/data` | sieffs, one `FFS_0` volume over the flash's data region (D68) | the phone's own FFS partitions where the stock firmware keeps them, `/data` (`FFS_0`), `/cache` (`FFS_1`), `/config` (`FFS_2`), **read-write on the phone's flash** (D38 amended 2026-12-11, "Writing the FFS" below; until then the changes were kept in RAM, "RAM for changes (until 2026-12-11)"); nothing is formatted; a volume that can't be read mounts read-only, and a setting changed then holds until the next start (`lib/settings`, `-EROFS`) |
| `/rom` | FW89's MIDP 2.0 classes, read in place from the flash | the same, from SDRAM: nothing is copied to `/data` (D68) |
| DSP stream | the image's own copy | the same: the payload carries the stream, taken at build time from `FW89_FULLFLASH_<B>` (or `FW89_AUDIO_<B>`) and checked against the board's hashes (`tools/dsp_bundle.py`); the phone's flash is never read for it, so any firmware version, patched or not, boots the DSP (D12 amended 2026-12-14; until then RAM boot searched the stock firmware for it, [hw/dsp-boot.md](hw/dsp-boot.md) fact 23). A build without the fullflash, or with no accepted stream in it, fails (D124) |
| Demand paging (D89) | disabled | optional libraries use a bounded cache when a matching `fw89.img` is mounted on the card |
| Audio script, MIDI bank, NTC table, SRT tones | the image's own copies | the same: bundled into the payload at build time from `FW89_FULLFLASH_<B>` and checked against the accepted hashes (`tools/embedded_audio.py`, D124); the phone's firmware is never searched or read for them, so a patched or unlisted firmware version plays and charges like the base's. Until 2026-12-18 the RAM boot searched the stock firmware for them, with the base's script in a payload placeholder as the fallback (D85) |
| Memory card | read/write | read/write, the same (D38 amended 2026-12-10; read-only before) |
| PMIC | every value FW89 needs | **only the stock's values** (below); CHARGE_CONTROL never written |
| Radio (GSM) | layer 1 and the Osmocom stack, receive and transmit | **on, transmitting** (D38 amended 2026-12-18): as in a flash image, the stack registers, takes calls and SMS and attaches GPRS, unless the owner set transmitting off or the start refused it (no IMEI, no transmit calibration): then it camps without registering. `fw89 radio off` stops layer 1 ("SIM and radio", below) |
| SIM | read and written by the stack | **read-only**: only commands that read reach the card |
| Backlight, volume at start | level 5, step 10/12 | level 1 (PWM 0x08), volume level 10 of 20 (owner, 2026-12-13) |
| `fw89 rww` | yes | no (it proves that code in flash runs while a partition is busy; a RAM boot's code is in SDRAM) |
| Fonts | every range of `tools/fonts/fonts.toml`, CJK included, read in place from the flash | **no kana, kanji or Hangul** (the `flash_only` ranges; D66's owner amendment): such characters, in file names or tags, draw as missing glyphs; the CJK fallback fonts keep only the arrows the UI's strings use. About 1 MB less in SDRAM on the EL71 |
| Boot image | one copy of the snowflake (deflated RGB565 plus alpha), put on the theme's glow in the heap while the boot or shutdown screen is up | the same (D66's owner amendment): storing it once instead of once per theme took 216 KB off the EL71 debug payload and 62 KB off the S75's |
| Banner | `FW89 … os=nuttx` | `FW89 … os=nuttx ram-boot (FFS read-write)`; the bare payload `… ram-boot (flash read-only)` |

## Demand paging

The cable payload and the card’s `fw89.img` are the same file. Both load in full and pass
the usual image check. Once the card is mounted, the driver compares the file size and
256-byte header (including the build digest), records the file’s sectors and checks three
sample pages. If the file is absent or fails these checks the payload stays resident.
The S68 always stays resident.

With a match, the driver returns the optional libraries’ original memory to the heap and
keeps a cache of up to 1 MiB of 4 KiB pages, allocated from the heap. A missing page loads
directly from the card. The pager checks its CRC against the original RAM copy’s CRC before
allowing execution. The display, card driver, interrupts, scheduler and pager stay resident.

Keep the card inserted while paging. Writes to the open image fail with `EBUSY`. Removal
prints a warning. The next uncached access stops the phone unless the same image is remounted
at the same sectors first. The debug command `fw89 paging` reports the active mode, cache use,
faults and fill times. See [the paging study](spikes/S-demand-paging.md) for measurements
and [D89](decisions.md) for the proposed policy.

## Writing the FFS

A RAM boot writes the FFS on the three kinds of flash FW89's driver drives: Intel's command set
(CFI 0001, the emulator's S75 chips 0089:880D and 0089:881C), ST's 0200 (the EL71's and S68's
0020:8819), and AMD's 0002 (the Spansion S29WS256N, 0001:227E:2230, two dies in the owner's S75,
D38 amended 2026-12-11; [hw/nor-flash.md](hw/nor-flash.md) facts 27–36). On any other chip the
volumes mount **read-only** (`data: probe no CFI flash: the FFS mounts READ-ONLY`) instead of not
at all: no command reaches the chip. On the S75 a volume that still has protected
sectors after the volatile DYB check mounts read-only (below).

The owner, 2026-12-11: "let's switch the RAM boots to support writes, I'm confident enough in
sieffs now" (D38 amended). The RAM-boot image mounts the phone's FFS volumes read-write and
writes them with sieffs as the stock firmware's own file system (D67); the stock firmware reads
what FW89 wrote at its next start. Everything else on the flash stays as it was. The console says
so right after the banner's `ram-boot (FFS read-write)`:

```
data: /data /cache /config the phone's FFS, READ-WRITE: FW89 writes the phone's flash
```

**Before the first write-enabled RAM boot, take a fullflash backup** (the web-tools flasher's
read, twice, compared, as D38's order has it). A battery pull no longer undoes what FW89 did to
the FFS; a sieffs bug could leave a volume the stock firmware repairs or, at worst, formats. The
backup gives the files back.

What may be written: the erase blocks of the board file's `[[stock_ffs]]` volumes
(`boards/<board>.toml`; boardgen checks that they lie in the data region, on erase blocks, without
overlap):

| Board | FFS_0 `/data` | FFS_1 `/cache` | FFS_2 `/config` |
|---|---|---|---|
| EL71 | 0xA2840000, 71 × 256 KiB | 0xA3A00000, 20 × 256 KiB | 0xA2040000, 32 × 256 KiB |
| S68 | 0xA21C0000, 107 × 256 KiB | 0xA3C80000, 10 × 256 KiB | 0xA1C00000, 23 × 256 KiB |
| S75 | 0xA1C00000, 222 × 128 KiB | 0xA37C0000, 16 × 128 KiB | 0xA39C0000, 46 × 128 KiB |

How everything else is kept from being written, each layer alone enough:

1. **The NOR driver's range check.** `hal_cfi_writable()` is the table above (compiled from the
   board file into `fw89_board_stock_ffs[]`). Every driver entry that unlocks, locks, programs,
   erases, suspends or resumes returns `HAL_CFI_ERR_REFUSED` outside it before it sends anything,
   and the flash map (`flashmap_check`) panics on such an address.
2. **One store routine.** `hal_cfi_put()` (`hal/src/cfi/cfi_bus.c`) is the only code that stores
   to the flash: on an Intel/ST chip it refuses any command but Read Array, Query, Read Identifier,
   Read Status and Clear Status outside the table; on an AMD chip it lets through only the cycles
   of the ID, program, erase and reset sequences (`cfi_amd_allowed()`), with every program word,
   write-buffer word and confirm and sector erase inside the table, and refuses everything else,
   every protection, lock-register, configuration, Secured Silicon, chip-erase, unlock-bypass and
   suspend command among it (`hal_panic`, the phone stops before the bus sees it). It lifts the
   window's write protection for its one store, IRQ masked.
3. **EBU.** Every flash chip select keeps BUSCON bit 31 (write protection) set; only
   `hal_cfi_put` clears it, on CS4 (CS0's alias) or CS2, around its store.
4. **MMU.** BCORE, EELITE, the firmware and the apps area are mapped
   read-only: a store there faults before it reaches the bus.
5. **Link-time check.** `tools/ramboot/check_flash_writes.py` fails the build unless `hal_cfi_put`
   calls `hal_cfi_writable` and `cfi_amd_allowed` before its one halfword store and can panic,
   `cfi_amd_allowed` calls `hal_cfi_writable`, no `cfi_amd_*` function stores a halfword itself
   (the AMD sequences reach the flash only through `hal_cfi_put`), `hal_cfi_writable` reads
   `fw89_board_stock_ffs`, and no FW89 source but the NOR driver's `cfi_bus.c` and the boot's EBU
   set-up (`hal/src/boot/ebu.c`, `head.S`) names an EBU window register (the compiler forms those
   addresses arithmetically, so the sources are checked, not the disassembly). The flash-boot EBU
   routine (which writes the read configuration register), `up_progmem*`, MTD flash writers, the
   crash log's writer and stock code are still denied by name, and the ID probe is checked as
   below. `tools/fw89.py build --ram` and `os/bare/build.sh --ram` run it before making the
   payload (`test/host/tools/test_ramboot.py` `FlashWrites`, `FlashIdProbe`).
6. **A test on the phone.** `fw89 flash-refuse` asks the driver to program 0xFFFF words (which
   change nothing on a NOR flash, should the driver ever accept one) at the start of every board
   region and around each volume's ends, straddling them too, and prints `flash-refuse: OK <n>`
   when every one was refused (`-11`).

**Reading while writing.** The volumes' reads go through the same lock as their programs and
erases (`fw89_data.c`), so nothing reads a partition sieffs has put in status mode. What else FW89
reads of the flash while it runs (EELITE's battery calibration at start; not the DSP stream,
audio script, temperature table or MIDI bank, which the payload carries, D12, D124) lies in other read-while-write partitions: the EL71's 8 MiB partitions
0–2 against the volumes in 4–7; the S75's chip 1 (2 MiB partitions) up to 0xA1000000 against the
volumes from 0xA1C00000 and on chip 2. The Spansion part's banks are 2 MiB too, sixteen per die
(EELITE in die 0's bank 0, the firmware and apps area in banks 0–7, the volumes in bank 14 up
and on die 1), so the same holds on the owner's S75; `flashmap_shares_partition()` reads the banks
from the chip's CFI. A volume that shares a partition with those regions is
mounted read-only (`data: FFS_<n> shares a flash partition with <region>: read-only`); none does
on the three boards. Code, fonts and `/rom` are in SDRAM. An erase takes about 1 s (at most about
4 s by the Intel/ST chips' tables, 8 s by the Spansion's); the driver waits for it in 1 ms sleeps,
so the watchdog's lease holders (the UI, 20 s; powerd, 10 s) keep running.

**On the Spansion part** (the owner's S75) every sector also has a protection bit the stock
firmware manages itself: at its start it protects every sector (DYB) and unprotects the FFS volumes
and EELITE again ([hw/nor-flash.md](hw/nor-flash.md) fact 34), and those bits are lost at power-off.
At stock mount FW89 uses the [S75 sector handler](hw/s75-flash-boot.md) to clear only
the volatile DYBs of protected stock FFS sectors on the verified Spansion part.
It reports verified clears per volume. The combined autoselect check includes persistent
protection. If any sector stays protected the whole volume remains read-only. The ordinary
program and erase paths still refuse a protected sector. See D38 and NOR facts 34–36.

### The ID probe

The first flash commands (D38 amended 2026-12-10, owner: "Yes"), before the NOR driver's. Once at boot,
in `hal_boot_ebu_ram()` from SRAM with IRQ and FIQ masked, before anything reads the flash (the
FFS mounts come much later), `hal/src/boot/flash_id.S` reads each die's
identification as the stock firmware does ([hw/nor-flash.md](hw/nor-flash.md) facts 22–26):

1. CS0 is disabled; CS4 maps CS0's die at 0xA0000000 (64 MiB, BUSCON 0x80520637, BUSAP
   0xFFFFFFFF); IRQ and FIQ are masked and BUSCON4's WRITE bit cleared.
2. 0x98 (CFI Query) at 0xA0000AAA; the query words 0x10–0x14 ("QRY", the command set) and 0x27
   (the size) read; 0xFF (Read Array) at 0xA0000000.
3. Only if "QRY" and command set 0x0001, 0x0003 or 0x0200: 0x90 (Read Identifier) at
   0xA0000000; the manufacturer and device words read; 0xFF at 0xA0000000. Command set 0x0002
   (AMD): autoselect as the stock (fact 23): 0xAA at 0xA0000AAA, 0x55 at 0xA0000554, 0x90 at
   0xA0000AAA; the manufacturer and device words 0x00, 0x01 and 0x0E read; 0xF0 (Reset) at
   0xA0000000.
4. WRITE set again, interrupts restored, CS4 cleared.
5. The same for CS2's die through CS6 at 0x90000000.

Then CS0 (and on the S75 CS2) get their write-protected asynchronous windows as before. On the
EL71 and S68 the CFI sizes decide CS2: CS0 64 MiB → one 64 MiB window; CS0 32 MiB and a 32 MiB
die on CS2 → CS0 32 MiB, CS2 at 0xA2000000; CS0 32 MiB and no answer on CS2 → CS0's 64 MiB
window; anything else, or no answer from CS0 → the read comparison of the two halves as before
(fallback). Two lines follow the banner:

```
flash: cs0 64 MiB by id (e59f00f8 50ee26e1 00000000)
flash id: cs0 0020:8819 cfi 0200 64 MiB, cs2 none
```

`by id`, `by reads` (fallback) or `by board` (the S75, fixed two chips); the words are the first
read sample at +0, at +32 MiB and on CS2 (0 when not read). Each die: manufacturer:device, CFI
command set and size, or `none` without a CFI answer; an AMD die adds its second device word
(`0001:227e:2230 cfi 0002 32 MiB`). In the emulator: EL71 and S68 `cs0 0020:8819 cfi 0200 64 MiB,
cs2 none`, S75 `cs0 0089:880d cfi 0001 32 MiB, cs2 0089:881c cfi 0001 32 MiB`, and with
`--device siemens-s75+spansion` (`tools/emu/emu.py`, the owner's dies) `cs0 0001:227e:2230 cfi
0002 32 MiB, cs2 0001:227e:2230 cfi 0002 32 MiB`; the emulator's chips answer both modes, and
`test/emu/ramboot_test.py` checks the line against them. Right after the probe, CS0's IMEI is read
from its OTP (D38 amended 2026-12-11, the IMEI; [hw/imei.md](hw/imei.md)), and a third line
follows: `imei: <15 digits> (otp pr1, cfi 0200)` (`otp secsi` on an AMD die), or `imei: unknown
(<why>; ...)`.

## PMIC allow-list

In RAM-boot images `hal/i2c` checks every write to the PMIC's address against
`hal/src/pmic/pmic_allow.c` and refuses anything else with `pmic: refused 0x<reg> = 0x<value> (not
a stock write)` and -EPERM. The list holds only registers FW89 writes, with values the stock
firmware writes on the same phone ([hw/pmic-stock-writes.md](hw/pmic-stock-writes.md), traces
S-S75 and S-EL71, and the earlier audio traces). `test/host/tools/test_ramboot.py` checks the
compiled list against that table for both boards; `test/emu/ramboot_test.py` checks every PMIC
write in its traces against it.

The list was traced on the Dialog part 0x85 (the stock's PMIC type 2). It holds for every
identification, as the stock runs with every one ([hw/pmic.md](hw/pmic.md) fact 35):
`hal_pmic_allowed(id, reg, value)` takes the identification read at start, and the registers
whose stock values depend on the type (SUPPLY_ENABLE_1, SUPPLY_CONTROL_1, RF_VOLTAGE and
LIGHT_CONTROL) get that type's values from the stock's code (facts 24-36, the table "What FW89
does for each identification", `hal/src/pmic/pmic_type.c`), as no trace can show another type.
On the S75 and S68 every type gets the values below; on the EL71 types 0, 1, 4, 5 and the
unknown type differ in those four registers. The owner's S75 has the ST part 0x25 (type 3), the
same list as 0x85. If the identification couldn't be read, every PMIC write is refused with
`pmic: refused 0x<reg> (the PMIC's identification wasn't read)`. Register reads are never
refused. `test/host/hal/test_pmic_types.c` checks each type's writes and list against the facts.

The audio-routing script's writes (D85) are the stock's own source of the audio block's values,
so they pass by a flag rather than the list: `hal_pmic_script_write()` takes registers 0x40-0x5C
only and sets the flag under the PMIC lock for its one write; SWITCH_MUX_5 keeps the type's mask
(fact 33). Any other write, and a script write outside the block, is still checked as below.
`test/emu/audio_route_test.py` checks those writes against the script's own simulation instead.

| Register | Allowed values | Stock source |
|---|---|---|
| 0x03 IRQ_MASK_1 | 0A | boot, both |
| 0x04 IRQ_MASK_2 | 40 | boot, both |
| 0x06 SUPPLY_ENABLE_1 | 0D, 1D (EL71 unknown type: 00, 10) | boot (0D, then 1D with audio), switch-off 0D, both |
| 0x09 SUPPLY_CONTROL_1 | S75, S68 FF; EL71 types 0, 1 B7, other types none | start ([hw/pmic.md](hw/pmic.md) facts 23, 25, 36) |
| 0x0A SUPPLY_MODE | 06 | boot, both |
| 0x07 SUPPLY_ENABLE_2 | 09, 0B | USBHS1 off and on ([USB traces](hw/usb.md)) |
| 0x07 SUPPLY_ENABLE_2, 0x0D, 0x0E POWER | S75, S68: 09, 00, 10 | their boot image; written only by `fw89 sim pmic-stock` ([hw/sim.md](hw/sim.md) fact 20) |
| 0x08 RF_ENABLE | 01, 03 | the radio's start, all three phones (VRF1, then VRF1 and VRF2; pmic-stock-writes S-RF) |
| 0x0B RF_VOLTAGE | 12, 1A (EL71 types 0, 1 and unknown: 00, 08) | the radio's start, all three phones (VRF1, then VRF2 too, at 2.85 V; VRF3 level 1) |
| 0x0C LIGHT_ENABLE | 07; EL71 also 05; S75 05 only while the W2182 holds the flash LED off | light init; backlight on |
| 0x12, 0x13 LIGHT_PWM1/2 | S75 00-28 and 40; EL71 00-40 | backlight fade and boot peak |
| 0x14 LIGHT_CONTROL | 3A; EL71 also 3E; S75 3E only while the W2182 holds the flash LED off (EL71 types 0, 1: 01, 05; 4, 5: BA, BE; unknown: 00, 04) | boost off; boost on (backlight) |
| 0x40, 0x41, 0x45, 0x51, 0x54 GAIN_0/1/3/6/9 | 39 | boot; S75 playback stop (40, 41) |
| 0x44 GAIN_2 | 79 | boot, both |
| 0x42 MONO_CONTROL | 00; S75 01, EL71 02 | playback stop / start |
| 0x43 STEREO_CONTROL | 00; EL71 also 22, 01 | playback stop; EL71 headset mono and stereo (dsp-audio-el71 facts 35, 49) |
| 0x48, 0x49, 0x4A, 0x4B, 0x4C, 0x4D, 0x4E, 0x56, 0x57 | 00 | boot, playback stop |
| 0x4F SWITCH_MUX_4 | 00, 03 | playback stop / start |
| 0x50 GAIN_4_5 (loudspeaker) | 39, B9; S75 87-A3 every second (steps 16-2); EL71 88-98 every second and 82-87 (steps 2-16) | boot, mute/stop, the volume sweeps |
| 0x52 DAC_CONTROL | 00, 72, 70 | playback stop / start; 70 stereo (dsp-audio-s75 fact 16, dsp-audio-el71 fact 49) |
| 0x53 GAIN_7_8 (headset) | 39, B9; EL71 also 91-AD every second | boot, stop; EL71 headset steps (fact 39) |
| 0x55 SWITCH_MUX_5 | 00; EL71 also 0C | stop; EL71 headset |
| 0x59 SAMPLE_RATE | 60, 70, 80 | 32 kHz family, 44.1 kHz, 48 kHz (dsp-audio-el71 fact 12, dsp-audio-s75 fact 16) |
| 0x5A STEREO_MODE | 03 | boot, playback start |
| 0x5B I2S_RX_CONTROL | 72 | playback start |
| 0x5C I2S_TX_CONTROL | S75 72 | S75 playback start |
| 0x0E POWER | EL71 14 | EL71 switch-off; the S75 never writes POWER |

Not allowed, on purpose: CHARGE_CONTROL (0x10; D38: RAM boot never touches charging, so
`power_charger_init()` skips its start-up bit-3 clear, and the fault-event clear would be refused
and logged); POWER on the S75 (its switch-off then ends as the stock's does, with the 112.5 ms
watchdog toggles, [hw/pmic.md](hw/pmic.md) fact 14); the S75 headset route (never traced, D11);
the S75's backlight-on values LIGHT_ENABLE 05 and LIGHT_CONTROL 3E unless
`hal_w2182_flash_held_off()` (D46). LIGHT_CONTROL's LED2 bit is EXTBOOST_EN, and the S75's boost
output VBOOST also feeds the camera flash LED, whose enable is the W2182's GPIO3
([hw/board-s75.md](hw/board-s75.md) facts 45–47). With them and the W2182 not set up the owner's
S75 lit the flash LED steadily (run 6, [hw/s75-hardware-run-1.md](hw/s75-hardware-run-1.md)).

**S75 display: the boost gate (D46).** Before the display starts, `hal_dif_init()` runs
`hal_w2182_hold_flash_off()` ([hw/w2182.md](hw/w2182.md), "Sequence"): the W2182 is powered, its
GPIO block set to the stock's values and GPIO3 (the flash LED's enable) read back as an output
driven low. Only then may the backlight boost start: `hal_light_display()` and the allow-list
above both ask `hal_w2182_flash_held_off()`. If the read-back fails (or the chip doesn't answer,
as in the emulator), the W2182 is powered down again, `w2182: flash LED not held off (…): powered
down, no backlight` and `dif: no display without the W2182` are logged and the display and UI
don't start (`fw89_main: ui -19`). With the flash LED held off the display and UI start and the
backlight comes on at level 1, but the W2182's own display set-up isn't reproduced yet, so the
screen probably stays white ([hw/w2182.md](hw/w2182.md) facts 18-23). The EL71 is unchanged.

**S75 sound: none in RAM boot.** The S75's I2S link from the SGOLD2 to the PMIC passes through
the W2182 too ([hw/board-s75.md](hw/board-s75.md) facts 29, 48, 49): tones and the player run and
the PMIC is set up with the stock's values, but the speaker stays silent until the W2182 set-up
exists.
FW89's audio supply write is the stock's whole value 0x1D in RAM-boot images, not the
read-modify-write of the flash image (which gives 0x3F after reset, a value the stock never
writes).

**Levels:** the backlight starts at level 1 (PWM 0x08) and its top level is the stock's 0x40; the
volume starts at step 2 (S75 0xA3, EL71 0x98): the DSP manager's default step and audiod's
default level (1 of 20, which maps to step 2). Its top step is the stock's maximum (0x87 and
0x82).

## Hardware kit serial upload

The kit's BSP console, boot.sh and ram89 share a keyboard handler. At 1625000 baud
the eight-byte receive FIFO fills in 49 µs. The host spaces terminal bytes by
4 ms and pauses for 50 ms after Enter to give the phone time to drain it.
CR, LF and CRLF each send one CR. Ctrl-C or Ctrl-] cancels queued text.
Binary uploads and piped input keep their original timing.

For an older kit with the unpaced BSP keyboard patch, apply
`patch -p1 -d /path/to/FW89-hw < tools/ramboot/bsp-console-pacing.patch`
once. This updates the live host and its companion patch. A loader refresh
leaves both intact. Run `python3 tools/ramboot/check_console.py --kit /path/to/FW89-hw`
to check terminal handling without a phone. Reconnect any open session.

If a boot reply or console payload is malformed, the kit prints up to 10 KiB
of **received bytes** to stderr before the original error and nonzero exit.
The diagnostic includes the rejected bytes, preserves UTF-8 and line feeds,
and escapes binary and terminal controls as `\xNN`. It stops after 250 ms
without data or 2 s total. The upload protocols retain their shorter retry
drain windows. A successful retry stays quiet apart from normal progress.
A NUL after a complete line still ends a test normally. After a malformed
completion or a rejected host command, remaining bytes are displayed only.

To update an older kit, after the progress and paced keyboard patches, run
`patch -p1 -d /path/to/FW89-hw/bsp < tools/ramboot/bsp-boot-diagnostics.patch`
once and refresh the RAM loader with the kit tool. The BSP change covers
S66 and the original loader on all boards. The new RAM89 script also
reports bad ready, block and verification frames. Run
`python3 tools/ramboot/check_replies.py --kit /path/to/FW89-hw` with the
kit's Node dependencies installed to exercise both loaders on pseudo-terminals.

Run `./el71.sh fw89`, `./s75.sh fw89` or `./s68.sh fw89` in the hardware kit as before.
The full image (including `./s68.sh fw89-cs2`) uses ram89. The port, speed, progress and
interactive console stay on the same cable. For the original 4 KiB transfer use, for example,
`RAM89=0 ./el71.sh fw89`. Bare and probe commands still use the original path.

The BSP preloader sets up SDRAM and negotiates the speed as before. It loads a small second
stage (`hal/ramboot`) at 0x00082000 in internal SRAM. This stage links the BSP's
`loaders/flasher89/src/frame.c`, LZ4 decoder and XXH32. It has no flash driver. Stock
flasher89 targets CFI flash and cannot start a RAM image. Never feed FW89 to its write command.

The host (`tools/ramboot/ram89.mjs`) checks the image header, length and SHA-256 before
opening the port. The receiver sends an empty OK with sequence zero when ready. Both ends
use [flasher89 frames](../third_party/bsp/loaders/flasher89/src/frame.c) with two new commands.
All fields below are little-endian 32-bit words except the data bytes.

- `0x30` carries offset, decoded length, XXH32 of the decoded bytes and the block itself.
  Blocks start at multiples of 64 KiB, in order, at 0xB0000000 plus the offset within the
  16 MiB SDRAM. A shorter wire block means LZ4. The receiver verifies the decoded bytes in
  SDRAM and replies with OK and the request sequence. The host retries a damaged or missing
  reply up to four times. Repeating the last block is safe.
- `0x31` carries the total length and a chained XXH32. Starting with seed zero, each decoded
  block's hash seeds the next one. The receiver checks the FW89 RAM flag and length, reads
  back the whole image, and only on a match acknowledges and starts it at 0xB0000000.
  Rejections give an empty NAK with sequence zero. The host never retries the jump.
  FW89's two image checks still run.

Debug images from f9b8b38, counting the main transfer only, with no retries. The ram89 byte
counts include the final command and reply. The extra stage is about 5 KB. The old path also
runs a bitwise CRC twice over the image at 26 MHz. Cable timings still need a hardware run.

| Board | Original requests | ram89 requests | Original bytes | ram89 bytes |
|---|---:|---:|---:|---:|
| EL71 | 1921 | 121 | 5,968,243 | 5,427,340 |
| S75 | 1767 | 111 | 5,644,702 | 5,136,385 |
| S68 | 1765 | 111 | 5,636,640 | 5,132,926 |

## Loading with boot.sh (S75 first, FT232R cable)

`boot.sh` sends the preloader at the boot ROM's 115200 baud, switches to `--speed` with SET_SPEED,
loads the payload in 4 KiB LZ4-compressed requests and starts it, then prints the phone's serial
output until a NUL byte or Ctrl-C. It doesn't send the keyboard to the phone. FW89 keeps the
console at the `--speed` rate.

**Speed: 115200 is the reliable path; faster rates need the host fix.** The owner's cable is an
FTDI **FT232R** (the PL2303 one was broken). On the owner's S75
([hw/s75-hardware-run-1.md](hw/s75-hardware-run-1.md); [hw/uart-boot.md](hw/uart-boot.md)
facts 14-18):

- **The race:** boot.sh's host library sends SET_SPEED, waits for `drain()` and switches its own
  rate at once. With the FT232R the end of the request was still leaving the adapter, the phone
  got a broken request, dropped it without an answer and stayed at 115200; every HELLO at the new
  rate then failed (`Timeout, preloader is not responding.` right after `CPU detected`). 921600
  failed once in one try, 460800 twice in three.
- **The fix:** a 20 ms pause after `drain()` in `Preloader89.setSpeed()` (@sie-js/serial). With it
  the owner's phone loaded at 460800 and 614400 without a failure. It is a local change in the
  owner's copy (/workspace/FW89-hw/bsp/node_modules), not in the bsp or this repo; the report for
  the bsp and @sie-js/serial is
  [emu-gaps/2026-12-06-bsp-set-speed-unrecoverable.md](emu-gaps/2026-12-06-bsp-set-speed-unrecoverable.md).
- **Measured with the FT232R:** 115200 (no switch: works without the fix); with the fix 460800,
  614400 and **921600** load and run (921600: about 30 s for the S75 debug payload; the owner's
  helper now defaults to it). **1228800 isn't usable:** the FT232R makes 1.2 MBd there (−2.3 %);
  the load completed but FW89's console was garbled.
- **Without the fix:** use 115200 (`./s75.sh fw89-slow` on the owner's PC; the S75 debug load
  takes about 2.5 min). 460800 then works about one time in three; after a timeout take the
  battery out and try again (the preloader stops serving the PMIC watchdog after a lost switch,
  and the phone switches itself off a few seconds later anyway).
- The bsp's default **1,625,000** (exact for the phone: 26 MHz / 16, BG 0, FDV 0) **can't be made
  by an FT232R**: it divides 3 MHz by n ≥ 2 in steps of 1/8 (plus the special 3 MHz and 2 MHz),
  so the nearest rates are 1.5 MBd (−7.7 %) and 2 MBd (+23 %). Always pass `--speed`
  ([emu-gaps/2026-12-06-bsp-default-speed-ft232r.md](emu-gaps/2026-12-06-bsp-default-speed-ft232r.md)).

**Load times** (`node tools/ramboot/loadtime.mjs PAYLOAD…`: the bytes on the wire after the host's
own LZ4, the preloader's bitwise CRC at 26 MHz per request and at GO, and 2 ms of USB turnaround
per request; an estimate, check it against the first real load):

| Payload | Size | On the wire | 115200 | 460800 | 921600 |
|---|---|---|---|---|---|
| S75 bare | 4.9 KB | 4.4 KB | 1 s | 1 s | <1 s |
| S75 release | 2.02 MB | 1.52 MB (75 %) | ~2 min 25 s | ~45 s | ~29 s |
| S75 debug | 2.11 MB | 1.59 MB (75 %) | ~2 min 30 s | ~47 s | ~30 s |
| EL71 release | 3.15 MB | 2.17 MB (69 %) | ~3 min 30 s | ~66 s | ~42 s |
| EL71 debug | 3.24 MB | 2.24 MB (69 %) | ~3 min 35 s | ~68 s | ~44 s |

About 11 s of the S75 debug load is the preloader's bitwise CRC (11 ms per request and
5.7 s at GO), not the cable. The full image is acceptable even at 115200 (two and a half minutes),
so no smaller payload is needed. The release build saves little (the decoders are in both) and has
no console commands, so use the debug build. A smaller payload (a small first stage that
unpacks the rest on the phone) would gain little: the host already compresses every 4 KiB
request with LZ4, and even deflate over the whole image (`gzip -9`, 1.17 MB for the S75 debug
payload against 1.59 MB on the wire) would save about 9 s at 460800 and 40 s at 115200.

**Command lines** (Linux; the FT232R shows up as `/dev/ttyUSB0`, check with `ls -l /dev/serial/by-id/`):

```sh
cd /path/to/FW89
# 0. (T7.4's step, before any FW89 code, D38) a bsp example over the same path, for example
#    examples/chip_id (prints SCU_MANID and SCU_CHIPID, serves the watchdog, nothing else),
#    built outside the submodule (once: git -C third_party/bsp submodule update --init third_party/printf).
#    The emulator prints SCU_MANID=1823 SCU_CHIPID=1B10; the low byte is the chip revision
#    (0x10 as in the bsp's board files), which tells whether the phone is a secure-boot part
cmake -S third_party/bsp/examples/chip_id -B tmp/chip_id -DBOARD=siemens-s75 && cmake --build tmp/chip_id
third_party/bsp/boot.sh -d /dev/ttyUSB0 --speed 115200 tmp/chip_id/app.bin
# 1. FW89's bare-metal payload, slow and small
third_party/bsp/boot.sh -d /dev/ttyUSB0 --speed 115200 build/s75-ram/fw89-bare.bin
# 2. full FW89 with the debug console, at the reliable rate (no speed switch)
third_party/bsp/boot.sh -d /dev/ttyUSB0 --speed 115200 build/s75-ram-debug/fw89-s75.bin
#    faster: needs the 20 ms pause after drain() in the host library (see "Speed"); without it
#    the switch often fails ("preloader is not responding"): battery out, try again
third_party/bsp/boot.sh -d /dev/ttyUSB0 --speed 921600 build/s75-ram-debug/fw89-s75.bin
# 3. typing commands: after "fw89_main: ui …", Ctrl-C boot.sh and open a terminal at the same rate
picocom --baud 115200 --noreset /dev/ttyUSB0
```

On the EL71 the same with `el71` in the paths.

## Hardware instructions (for T7.4)

The full staged procedure, with each stage's status and what to watch, is
[hardware-bringup.md](hardware-bringup.md); the steps below are its common part.

1. **Before:** charger unplugged; battery charged; the cable in the phone's connector and the
   FT232R in the PC; the phone **switched off**. Build the payloads on the PC first.
2. **Enter UART boot:** run the `boot.sh` line. It prints `Waiting for BootROM...`, sends the
   boot ROM's wake-up bytes and toggles DTR (which switches the phone on with cables wired for
   it). Then press the red key briefly (don't hold it). The boot ROM answers the host instead of
   starting the stock firmware, and `Connected via BSL` follows within a second.
3. **Success looks like this** (S75, bare payload at 115200):

   ```
   Waiting for BootROM...
   Connected via BSL
   CPU detected: PMB8876
   Preloader ready
   Loading payload: build/s75-ram/fw89-bare.bin [siemens-s75] -> 0xB0000000 (4860 bytes)
   <------- cut here -------
   FW89 3d5a8533 board=s75 hwid=400 cpu=104 sdram=16 ram-boot (flash read-only)
   SDRAM OK 15
   HB 1
   HB 2
   ```

   Full FW89 adds `flash: cs0 64 MiB by id (…)` (or, with a second die on CS2,
   `flash: cs0 32 MiB, cs2 32 MiB at 0xa2000000 by id (…)`; the S75 `… by board (…)`) and
   `flash id: cs0 …, cs2 …` ("The ID probe" above; note the IDs) after the banner,
   `tick: GPTU0 … Hz against the STM` right at the start and, 1 s later,
   `tick: 100 ticks in … GPTU0 interrupts`: note both numbers ([hw/timers.md](hw/timers.md)
   facts 9, 11). Then `pmic: id 0x85 …` (0x25 on the owner's S75, an ST part),
   `rom: /rom romfs, 224 KiB`, `data: /data /cache /config the phone's FFS, READ-WRITE: FW89 writes
   the phone's flash`, `fw89_main: midp 223 KiB in /rom`,
   `dsp: booted mask 0x0801 stream 14752 bytes sha256
   c7e5cd6a …`, then on the S75 either `w2182: id 0x574b1002, flash LED held off (…)` and
   `fw89_main: ui 0` (backlight on at level 1, the screen probably white, the flash LED dark) or
   `w2182: flash LED not held off (…): powered down, no backlight` and `fw89_main: ui -19`
   (screen and backlight stay dark, the console keeps working); on the EL71 `fw89_main: ui 0` and
   the screen lights at its lowest level.
4. **Stop and investigate, don't retry blindly, if:**
   - `EBL code is denied by bootloader.`: the chip has secure boot enabled (a fuse, not the
     revision: the owner's EL71 is r17 and not secure); the bsp's unsigned preloader is refused and nothing ran. FW89 has no signed path (and won't forge one).
   - nothing after `Waiting for BootROM...`: wrong port, cable not seated, or the key press came
     too early or late; take the battery out, put it back, try again.
   - `Timeout, preloader is not responding.` right after `CPU detected`: the speed switch was
     lost (the race under "Speed"). Battery out, then again, or use 115200.
   - the load stops with a timeout: use 115200.
   - any line `pmic: refused …`: FW89 wanted a PMIC value the stock never writes, or the PMIC
     isn't a part the list holds for; it wasn't written. Note the line for the coordinator.
   - **any light from the camera flash LED** on the back: take the battery out at once (a flash
     LED left on heats up) and report it; FW89 must never switch it on. On the S75 the screen
     backlight may come on only after a `w2182: … flash LED held off` line.
   - `display: panel strap abc: lr38826a` or `pcf8882`: a panel FW89 has no driver for; the
     display stays off, the rest runs.
   - `dif: DMA timeout: …` (two lines): the display's pixel DMA didn't finish; note both lines.
5. **Back to stock:** end the session without the battery where possible (below, "Ending a
   session"); otherwise take the battery out. The phone's FFS holds what FW89 wrote; nothing else
   on the phone was changed.

## Reading the S75's RS-MMC card (T3.4b)

The first S75 RAM boot printed `storaged: card unusable -124 (cd low)`: the card answered as an
MMC card, which FW89 refused then. FW89 now reads MMC, RS-MMC and MMCmobile cards
([hw/mmci.md](hw/mmci.md) facts 21–27). This step reads the owner's card (FW89 mounts it
read/write, as a flash image does, D38 amended 2026-12-10; the step's commands only read).

- **Payload:** the debug RAM-boot build:
  `python3 tools/fw89.py build --board s75 --ram --debug` → `build/s75-ram-debug/fw89-s75.bin`.
- **Risk class (D38): none.** The card is driven only with the stock S75's values for MMC cards:
  identification at 200 kHz, voltage window 2.8–3.0 V (OCR 0x00030000, the 2.9 V regulator),
  RCA 1, data at 12 MHz on the 1-bit bus, no bus-width or high-speed switch (no CMD6). The
  commands beyond the stock's are reads: CMD8 at the start (an MMC card ignores it in that state;
  it already got it in the first run), the sector-mode bit in CMD1, and on a card over 2 GB one
  512-byte EXT_CSD read. The steps below only read. The PMIC sees only the allow-listed stock writes.
- **Steps** (card in the phone, as it is; charger unplugged):
  ```sh
  # 921600 needs the host fix under "Speed" above; without it use 115200 in both lines
  third_party/bsp/boot.sh -d /dev/ttyUSB0 --speed 921600 build/s75-ram-debug/fw89-s75.bin
  # after "fw89_main: ui …" (the card works without the UI): Ctrl-C, then
  picocom --baud 921600 --noreset /dev/ttyUSB0
  fw89 card info
  fw89 fs ls /card
  fw89 card sum /card/<a file you also have on the PC>
  fw89 card raw 2048
  ```
- **Expected** (an example: blocks, size and CID depend on the card; "mmchc" instead of "mmc" for
  a card over 2 GB):
  ```
  storaged: card 1003520 blocks 490 MiB mmc clock 12000000 cid 15 01 RSMMC1 (cd low)
  storaged: mounted /card
  card: info state mounted error 0 blocks 1003520 sdhc 0 mmc 1 clock 12000000 gen 1 cd low ...
  fs: ls <the card's files and folders, with sizes> ... fs: ls done
  card: sum <size> <CRC-32> us <us> kib/s <k>
  card: raw 2048 us <us> kib/s <k>
  ```
  The CRC-32 must equal the PC's (`python3 -c "import sys, zlib;
  print('%08X' % zlib.crc32(open(sys.argv[1], 'rb').read()))" FILE`). The emulator gives about
  1400 KiB/s raw at 12 MHz; a real card may be slower.
- **If it fails,** note the line and stop: `card unusable -110` (ETIMEDOUT: the card stayed busy
  in CMD1 for 1 s; the stock allows 5 s), `-124` (EMEDIUMTYPE: no 2.8–3.0 V bit, or a sector-mode
  card without EXT_CSD), `-5` (EIO: an error bit in a response), `mount failed` (not FAT),
  `sd: read … failed (-84), retrying` lines (CRC errors on the bus: the pull-up question of
  [hw/mmci.md](hw/mmci.md) fact 12). None of these changes the card or the phone.
- **Rehearsed in the emulator:** `test/emu/ramboot_test.py --board s75 --payload fw89 --card mmc`
  loads the same payload through `boot.sh` with an MMC card (QEMU's eMMC model,
  [emu-gaps/2026-12-06-no-mmc-card.md](emu-gaps/2026-12-06-no-mmc-card.md)) and checks the
  `mmc … clock 12000000` line, the mount, a file written, read back, renamed and deleted, MP3
  playback from the card, and that the card image passes `fsck.vfat -n` and holds its original
  files afterwards.

## Ending a session

The EL71's battery is hard to take out, so every payload can end on its own:

- **Bare payload:** after `HB 20` it prints `PM_WADOG: no longer served, the PMIC switches the
  phone off within about 3 s` and stops serving the PMIC watchdog, as a stock hang would
  ([hw/watchdog.md](hw/watchdog.md) facts 10, 11, 21: the maximum is probably 3 s, at least
  2.2 s). The PMIC turns the phone off and records "watchdog max" (TURNOFF_REASON bit 1). It
  turns off, not resets: with no charger the phone stays off until the red key is pressed (from
  the register's meaning; not yet seen on hardware). `FW89_BARE_HEARTBEATS=N os/bare/build.sh
  --ram <board>` changes the count; 0 serves forever.
- **Full FW89, restart:** *Restart* in the idle screen's END menu (or `fw89 restart`) resets
  the phone through the SCU, as the stock restarts ([hw/watchdog.md](hw/watchdog.md) facts
  24–26). The boot ROM returns to flash. EL71 and S68 RAM builds request normal
  startup in SRAM because the stock can select switch-off when END is released
  ([stock controls](hw/watchdog.md#paired-stock-restart-controls-fact-34)). This change
  still needs physical confirmation on both phones. On a normal start the SD boot patch can load
  `fw89.img` again at 115200 baud. The cable loader does not repeat its upload. The
  [EL71 restart failure](hw/watchdog.md#el71-restart-report-2026-12-13) remains open.
  EL71 now switches off if the PMIC cannot confirm the shared boost is disabled. Before
  reset FW89 logs `power: restart: SCU reset as the stock's (...)`, drains the console and
  puts the phone the way the stock's own restart does (facts 27–31): it waits up to 0.9 s for the
  PMIC watchdog's window. The bsp host's console then ends: the reset pulls the line low, which
  it reads as its completion byte (before the drain, with a line still unfinished, as
  "unexpected completion byte inside test output"). Send nothing to the phone during the restart.
- **Full FW89:** `fw89 poweroff` on the console, or *Switch off* in the UI's END menu, runs the
  stock switch-off: DSP down, SUPPLY_ENABLE_1 = 0x0D, backlight off, PM_CHARGE_UC low, then the
  request POWER = 0x14 ([hw/pmic.md](hw/pmic.md) fact 13; allow-listed for the EL71 only) and the
  stock's watchdog loop (a toggle every 112.5 ms, below the window's minimum). If the request
  fails (refused or I2C error), the same loop is the fallback, as in the stock. The S75 never
  writes POWER, so there the loop alone switches the phone off, as the stock's S75 does.
- If none of that ends it: battery out.

## What can still change the phone's state, and how it is prevented

| What | Why it's safe or how it's prevented |
|---|---|
| Flash (firmware, EEPROM) | not written: the layers of "Writing the FFS"; the emulator test fails on any change outside the FFS volumes |
| FFS (`/data`, `/cache`, `/config`) | **written** (D38 amended 2026-12-11): the stock firmware sees FW89's files; take a fullflash backup first. The emulator tests boot the stock firmware on the written flash and find the files, also after a power cut in mid-write |
| PMIC registers | only stock values (allow-list in `hal/i2c`); all volatile, reset with the battery |
| Charging | CHARGE_CONTROL never written; the PMIC's own charging only runs with a charger, which stays unplugged (D38) |
| Memory card | read and written as in a flash image (owner, D38 amended 2026-12-10: "card was read-only, that was not intended"); a write-protected card mounts read-only (`os/nuttx/patches/0003-fat-read-only-media.patch`). The emulator test writes, renames and deletes a file and checks the card's FAT afterwards |
| RTC (date and time) | FW89 never sets the clock at start (D34); `fw89 time set` and a clock setting in the UI would change it: don't use them in RAM-boot tests (the stock firmware sets the time again) |
| Battery | no charging, so a long session discharges it; the PMIC's undervoltage cut-off protects it as with stock |
| Speaker and backlight | start at the lowest level; the highest reachable levels are the stock's own maxima. On the S75 the backlight stays off (below) |
| Camera flash LED and slider LED (EL71) | their switches are SGOLD2 pins (GPIO 63, 112, 17), put in the stock's rest state, output low, by `hal_light_init()` before the boost can start; the gates have 100K pull-downs too; the emulator test checks the three pins are at rest before LIGHT_CONTROL first enables the boost ([hw/board-el71.md](hw/board-el71.md) facts 63, 64) |
| Camera flash LED (S75) | its supply is the backlight's boost and its enable the W2182's GPIO3: the boost may start only after GPIO3 was read back as an output driven low (`hal_w2182_hold_flash_off()`, D46), in `hal_light_display()` and in the allow-list; otherwise the W2182 is powered down. The emulator test follows the W2182 bus in the MMICIF trace and fails any LIGHT_CONTROL boost write without that read-back (and, with no W2182 in the emulator, any boost write at all), and checks that MM_EN ends low |
| SIM and radio | **transmitting** as in a flash image (below), unless set off: the network and the SIM learn of the session as they would of the stock's |
| GPIOs, DSP, display, SDRAM | volatile, reset with the battery |
| Serial-switch enable (SERIAL_EN) | never driven by FW89, so the console stays as the boot ROM left it |
| A hang | the PMIC watchdog switches the phone off as it would on stock (the bare payload ends this way on purpose after 20 heartbeats); take the battery out if it doesn't |

## SIM and radio

The owner asked for GSM on in the RAM-boot images (D38, amended 2026-12-10), so layer 1 and the
Osmocom stack start as in a flash image, with the radio's rails at the stock's values (RF_VOLTAGE
0x12, RF_ENABLE 0x01, RF_VOLTAGE 0x1A, RF_ENABLE 0x03, the same four on all three phones,
[hw/pmic-stock-writes.md](hw/pmic-stock-writes.md) S-RF). **Transmitting** by default, as in a
flash image (D38 amended 2026-12-18, the owner: "default to TX on"): the transmit power follows
the network's level with the phone's own calibration the stock's way
([hw/gsm-l1-calibration.md](hw/gsm-l1-calibration.md) facts 27–38). The start still refuses it
without the phone's own IMEI or without its transmit calibration (`telephony: transmit refused
(...)`), and the owner's switch, Developer → GSM transmit or `fw89 radio tx off`, turns it off
from the next start. A session that doesn't transmit is configured without location updating
and without a PDP context: it finds the cell, reads its system information and the SIM, and
camps in limited service (`telephony: unregistered <network> signal <0-4>`); a call is refused
at once (-ENETUNREACH, the dialler's toast).

Until 2026-12-18 RAM-boot images were built with `SIEGSM_RECEIVE_ONLY`: layer 1 refused RACH,
dedicated channel and uplink data requests and sent the SIM only the commands that read. The
switch is still in siegsm (`GSM_L1_RECEIVE_ONLY`, `third_party/siegsm/include/siegsm/gsm_l1.h`);
no FW89 image sets it.

**`fw89 radio off|on`** (the debug console, flash and RAM-boot images) stops layer 1 under the running stack (the
TPU and the DSP's GSM work stop: nothing is received or sent, the rails stay at the stock's
values, as the stock EL71 never turns them off) or starts it again: `radio: off 0`,
`telephony: radio off`, the status `off` and calls refused -ENETDOWN; `radio: on 0`,
`telephony: radio on 0`, and the stack searches and camps again within about half a minute.
`fw89 radio` alone prints the state.

## RAM for changes (until 2026-12-11)

Until D38's amendment of 2026-12-11 a RAM boot copied each erase block it changed into RAM
(`CONFIG_FW89_RAMBOOT_DATA_KEEP` and `_RESERVE`, D68) and wrote nothing to the flash; a write past
the copies failed with `ENOMEM`. The section's measurements (cost per write, memory with a
MIDlet) are in this file's history before that date. One finding stays: **a refused write gives
back its space** (sieffs 17ef7ff and 455ba90): a file whose write or close fails is listed with
what the flash took, or not at all, and removing it frees everything; `ramboot_test.py` checks
it with 64 KiB files until `ENOSPC`, an 8 MB file and an OBEX push without LENGTH. Removing it
always finds room: every write leaves a gap for the directory record a deletion writes (D67,
2026-12-19).

## From the memory card (S75 v47, EL71 v45)

The same RAM-boot image also starts from the card, with no cable: a `.vkp` patch for the stock
firmware (FW89-hw `vkp/`, its `NOTES.md` has the code, the stock addresses and the tests) loads
`fw89.img` from the card's root when the stock creates its startup CSM, switches the backlight
and keypad lights off with the stock's own steps, and hands over in the state the bsp's preloader
leaves (26 MHz clocks, USART0 at 115200, flash in async reads, SDRAM at 0xB0000000). Without the
file, or with an image for another phone, the stock starts as usual. Nothing is written to flash.
The packages for the owner are FW89-hw `sdcard/s75/` and `sdcard/el71/`.

FW89 needs nothing special for it: the stock leaves USART0's autobaud detection on, which
`hal_usart0_init()` clears, and the console then runs at 115200 ([hw/usart.md](hw/usart.md) fact
7). The hand-over order on each board is in [hw/w2182.md](hw/w2182.md) fact 50 (S75) and
[hw/board-el71.md](hw/board-el71.md) facts 113 and 114 (EL71).

`test/emu/sdboot_test.py --board s75|el71 --flash PATCHED [--card fw89|nofile|none]` (not in
`check.sh`: it needs the patched stock flash) checks the light-off before the patch's first
clock change, the guarded pins (S75: the W2182's power pins; EL71: the flash LED and slider LED
switches), the console's rate and autobaud state at FW89's banner, and the stock's normal start
without the file or without a card. The patched flash is made with FW89-hw `vkp/build.py apply
VKP STOCK OUT`, with the stock's `.esn` sidecar copied next to it.

## Emulator test

`test/emu/ramboot_test.py --board el71|s75` (in `scripts/check.sh`'s emulator tier) boots both
payloads through `boot.sh` in the emulator's serial-boot mode (`emu.py start … --rw --serial
--wait-serial`: the emulator waits in the boot ROM; `boot.sh -d build/run/<name>/serial.pty`) on a
copy of the user's fullflash, and checks the banner, display test against the flash build's
golden (on the S75: that the display is refused with the W2182 unpowered), key log,
`power-info`, `dsp-info`, a 1 s tone at step 2 in the WAV, a read/write card
(listing works; a 64 KiB file is written, read back, renamed, read back and deleted; the card
holds its original files afterwards), a 2 s stereo 44.1 kHz MP3 played from the card by audiod at the start volume (status
and WAV), the tick's two lines (GPTU0 measured at 26 MHz, 100 ticks in about 100 interrupts)
and `fw89 time` advancing with the RTC over 30 s, that every PMIC write is a stock one and none goes to CHARGE_CONTROL, that the flash
LED stays off (EL71: GPIO 63 and 112 never driven high, GPIO 63, 112 and 17 at rest before the
boost starts; S75: GPIO 63 never driven high, no LIGHT_CONTROL boost write without a W2182
GPIO3 read-back held low, none at all in the emulator, the W2182 powered down again), that the bare
payload gives up PM_WADOG after `HB 20`, that `fw89 poweroff` on the EL71 writes POWER = 0x14
(the emulator doesn't switch off), that `fw89 flash-refuse` is refused everywhere it tries,
that the flash trace's unlocks, locks, erases and programs all lie in the stock FFS volumes, and
that the flash copy afterwards differs from the original only there, with FFS_0 changed (the
bare payload: byte-identical, no command but the ID probe's). The
radio, on every board: layer 1 and the stack start, the SIM is read, the stack camps on the
built-in cell (`telephony: unregistered 001-01 signal <1-4>`, the cell's blocks received), no
RACH, channel or uplink data request reaches layer 1, `fw89 radio off` publishes "off" and
`fw89 radio on` camps again; the built-in cell's GSMTAP copy (`--gsm-gsmtap` on a loopback address
of the instance's own) holds its downlink and **no uplink burst** from the phone, and the
emulator's SIM state file (`--sim-storage`) is byte-identical afterwards. A dialled number is
refused at once (EL71, S68).
At the end of the busy run (OBEX push, a stock MIDlet, the card, `/data` filled) `fw89 stack all`
lists every thread's stack high-water mark and the test prints those within 1 KiB of their size
(more than half used).

`test/emu/ramboot_stock_test.py --board el71|s75|s68` (the emulator tier's `ramboot-stock`; 77,
SKIP, without node-sie-ffs) checks that the stock firmware finds what a RAM boot wrote. On a copy
of the user's fullflash the fw89 payload writes `/data/fw89-stock`: files of 1,000, 60,000 and
1,500,000 bytes, a directory of three files, a file renamed and one removed; fills
`/data/fw89-stock-full` with 64 KiB files until `ENOSPC` and removes it (the used space comes
back); then starts a 2,000,000-byte file, and the emulator is stopped 0.3 s into it, as a battery
pull. A second RAM boot on that flash mounts the volumes (printing their repairs), reads every
finished file back and writes one more. Then the stock firmware boots on the flash to its idle
screen and lists and reads `/Data/fw89-stock` over OBEX (`test/emu/stock_view.mts`, node-sie-ffs's
end-to-end harness): every file with its size and, up to 64 KiB, its bytes; the renamed file
under its new name only, the removed one gone, the cut one gone or shorter, nothing else. The
stock idle screen is captured once per fullflash on a scratch copy into `build/cache/stock-ready/`
(the phone's own picture, never committed).

### Ballast

Filling `/data` through the phone costs host time by the megabyte: the emulator takes the
chips' program times, and the payload writes about 10 KB a second of phone time. The phone's own
FFS_0 has 10-14 MB free (S75 9.7 MB, S68 14 MB), so before 2026-12-20 every step that fills it
(`ramboot`'s `fill`, `big` and `push` on the S68, the same three parts of `ramboot-mmc`, and
`ramboot-stock`'s full disk) wrote that much, and those jobs took 35 to 72 min of the full check.
The EL71 and S75 `ramboot` parts were never affected: their FFS_0 is filled on the host first
(`sieffs_fill`, D68).

`--ballast KIB` (`ramboot_test.py` before the steps on a full `/data`, not `--part main`;
`ramboot_stock_test.py` before its first boot) does the same with the phone's files left as they
are: `test/emu/sieffs_fill.c` adds 64 KiB files under `/fw89-fill` on the host, in about 2 s,
until KIB are free. The phone then writes that much and sieffs's reserve; the steps and their
checks are unchanged (`ENOSPC`, the refused file and push, the space back, the flash trace and
the flash copy). `check.sh` uses 300 KiB, about what the D68 fill leaves, and 2048 KiB for
`ramboot-stock`, whose own files take about 1.6 MB before its full disk. 300 is better than more
on the S75: a nearly full SGOLD2 volume costs most per byte, so a larger margin only adds the
cheap part's time to it (S75 `ramboot-mmc:push`, measured side by side on 2026-12-20: 2171 s
without, 1221 s with 1024 KiB, 614 s with 300 KiB; S68 `ramboot:push` with 1024 KiB: 760 s).
`ramboot-mmc:main` keeps the FFS as it is.

*Owner, 2026-12-20: "Yes"* to what the ballast covers: the steps on a full `/data` write the
last few hundred KiB of a volume that the host filled, not the megabytes the phone's own FFS has
free. The fill of the volume to its end stays in the steps (dropping it was declined the same
day).

## Emulator tests' speed

The emulator tests load SGOLD2 RAM images (EL71, S75, S68) at 1625000 baud, the PMB887x's exact
rate (`ramboot_test.SPEED`, also paging and imgcheck): about 35 s less a boot than 921600 (S75
debug: 106.5 s to the UI against 141 s). The owner chose it on 2026-12-20 knowing that an FT232R
cable can't make that rate, so on hardware the RAM boot stays at 921600 (above). The S66 tests
stay at 921600.
