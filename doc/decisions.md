# FW89 design rules

These rules describe the current firmware. Each topic links to the implementation details and
hardware evidence. The D numbers are stable references used by the source, tests and manuals.
Update a rule in place when the system changes. Keep obsolete alternatives and change history
in Git.

- [Project scope and engineering rules](#project-scope-and-engineering-rules)
- [Targets and boot](#targets-and-boot)
- [Flash and storage](#flash-and-storage)
- [Packages and updates](#packages-and-updates)
- [Power and charging](#power-and-charging)
- [Diagnostics and recovery](#diagnostics-and-recovery)
- [Input and display](#input-and-display)
- [Apps and notifications](#apps-and-notifications)
- [Audio and DSP](#audio-and-dsp)
- [Camera and video](#camera-and-video)
- [Java](#java)
- [Radio and SIM](#radio-and-sim)
- [Connections and networking](#connections-and-networking)

## Project scope and engineering rules

### D1. Own code; stock binaries only where a rewrite is unrealistic

FW89 writes its own kernel glue, drivers, services, UI and apps. Running the stock core would
tie the UI to undocumented GSM messages and direct calls. FW89 uses stock binaries only where
rewriting them is unrealistic, such as the DSP startup stream ([stock-code.md](stock-code.md)).

Shared images build without a phone backup. The build checks the proprietary resources in the
[FW89-stock-resources](https://github.com/siemens-mobile-hacks/FW89-stock-resources) submodule
against its SHA-256 manifest. A supplied stock dump takes precedence for its model and must pass
the stock checks. Fullflashes, EEPROM, device identities and user files stay out of both
repositories. Emulator runs still need a copy of the phone's fullflash (D18).

### D2. Targets: the SGOLD2 and SGOLD phones, not E-GOLD

FW89 targets the PMB8876 phones (EL71, E71, S75, S68, C81) and the PMB8875 x65/x75 phones
([sgold-port.md](sgold-port.md)). They share the ARM926EJ-S core and the emulator models most of them.
The E-GOLD phones (x55) are out of scope: a 16-bit C166 core with segmented memory, a proprietary
compiler, much less memory and no emulator.

### D3. Emulator first; the bootcore stays

FW89 is developed and accepted in pmb887x-emu; real phones come later and rarely, so as not to risk
them. It replaces the stock firmware in the slot at flash offset 0x80000, without dual boot. The stock
bootcore is never rewritten: it is the recovery path (service-mode flashing works without a
firmware), and it needs no change, since the EL71's checks only the word `CJKT` at 0xA008003C before
jumping through 0xA0080038. See [hw/boot-handover.md](hw/boot-handover.md).

### D4. NuttX is the kernel and stays replaceable

Only `os/` may include NuttX headers. The register drivers in `hal/` get OS services through a small
contract (`hal/os.h`); services, UI and apps use POSIX and FW89's own APIs
([architecture.md](architecture.md#layers)). NuttX brings the VFS, MTD, pthreads, message queues, the
network stack and ARM926 support, so FW89 maintains only its chip, board and application code.

### D5. C17 for the firmware; Python or TypeScript for host tools

NuttX, LVGL and the codecs are C, so one language means no FFI and one style. Rust's ARMv5TE bare-metal
target is tier 3, without compare-and-swap atomics and without NuttX support; C++ would add a second
style and a libcxx for little gain. TypeScript is for tools where an `@sie-js` library already does the
work, as in `tools/fw89img`.

### D6. FW89's code is MIT; dependencies are permissive first

GPL code is used only when nothing permissive exists and the owner agrees. The images are not
permissive as a whole: installed images come with phoneME (GPL-2.0-only, D61) and those with telephony
Osmocom code (AGPL-3.0, D66). Policy and components: [../THIRD_PARTY.md](../THIRD_PARTY.md).

### D7. Hardware data comes from the pmb887x projects; FW89 writes its own drivers

The board files, register descriptions and flash CFI dumps in the hwdb submodule, and the register
headers and hardware-validated unit tests in the pmb887x-dev (bsp) submodule, are the source for
FW89's board tables and register definitions, so FW89 and the emulator are built from the same data.
Both submodules are read-only here. FW89 writes its own drivers, because the bsp's are thin, and uses
the bsp's `unit/` tests as a reference. The bsp's README asks for no AI-written contributions: FW89
sends nothing upstream, and only the owner forwards anything. See
[hw/platform.md](hw/platform.md#register-documentation) and
[../tools/boardgen/README.md](../tools/boardgen/README.md).

### D13. Emulator problems are reported, not worked around

An emulator bug or a missing model gets a report with a minimal reproducer in `emu-gaps/`, and work
on that item stops. A workaround would distort the firmware for real phones. Only the owner sends
anything to the emulator, bsp or hwdb projects. Rules, template and the open gaps:
[emu-gaps/README.md](emu-gaps/README.md).

### D14. Reverse engineering yields facts, never code

The stock firmware may be studied for hardware facts. Each is written up in `doc/hw/` with its
addresses, and code is written from the write-ups; decompiled code is never transcribed. FW89's own code is MIT. D1 identifies the separate vendor assets. The rules: [../AGENTS.md](../AGENTS.md).

### D15. Work lands on `main`

Remove a task worktree once its branch is merged. The emulator driver `tools/emu/emu.py` is based on SE89's `tools/emu.py`, which its owner
relicensed under MIT for FW89.

### D18. Checks run locally, on the user's fullflash

`scripts/check.sh` runs lint, builds, host tests and emulator tests; the emulator tests run on a copy
of the user's fullflash and are skipped without one. There is no synthetic boot stub that would let
them run without stock data, so a hosted CI could only build and run host tests. See
[testing.md](testing.md).

### D19. When unsure, follow the stock's sequence exactly

For a hardware sequence FW89 doesn't fully understand:
1. Do what the stock does: the same registers, values, order and delays, written up in `doc/hw/`.
   Don't "improve" it until the reason for each step is known.
2. If that isn't possible, FW89 may temporarily run a stock routine from a source allowed by D1.
   The build checks it against accepted SHA-256 hashes. Only self-contained routines qualify
   (no calls into the stock, no stock RAM state); otherwise replay its recorded register writes. Each
   is listed in [stock-code.md](stock-code.md).

This gets sequences that are hard to debug right on real hardware without guessing.

### D156. The stock's behaviour is the default, and exceptions are listed

Where FW89 and the stock firmware differ without a reason, FW89 changes to
the stock's behaviour.

- **What stays different is written down** in [stock-differences.md](stock-differences.md), or in the
  relevant subsystem guide.
- **FW89 may be safer or do more than the stock.** That is a reason; "it was written that way" is none.
- **The radio follows the stock closely,** because it can't be tried on a live 2G network.

Details: [stock-differences.md](stock-differences.md).

## Targets and boot

### D66. Features by firmware target

- All installed images include the Java VM and the Osmocom telephony stack (D61, D220).
  SGOLD2 RAM boot includes telephony too. The smaller SGOLD cable image omits it
  ([SGOLD feature support](sgold-parity.md)).
- The NSH image, bare-metal image and HAL tests are separate diagnostics.
- No image preloads music.
- RAM-boot payloads leave out the CJK ranges of the fonts, because a payload holds its fonts in SDRAM
  beside the heap while a flash image reads them in place.
- Pictures are stored once: the light wallpaper is tinted from the dark one at run time, and the boot
  picture is a snowflake with alpha over a glow drawn by code
  ([ui/README.md](ui/README.md#boot-image)). Licence texts are packed.

### D84. Shared images and phone detection

There are three images: `sgold2-132x176` (S75, S68, C81) and `sgold2-240x320` (EL71, E71), listed in
`boards/images.toml`, and `sgold` (the PMB8875 phones), defined in `tools/fw89.py`. Each has every feature and the drivers of all its phones.

- **Detection is read-only and comes before any board-specific write:** chip ID, flash dies, straps,
  bootcore. No match, or several, prints "Invalid HW" and switches the phone off.
- **A board accepts what its stock accepts,** read from the stock dumps by a tool with `--check`,
  not from one emulator profile or handset: [stock-analysis.md](stock-analysis.md),
  [hw/sgold-hwid.md](hw/sgold-hwid.md).
- **Boards name flash layouts, not chips.** A die with a command set that FW89 programs and a size
  that fits is accepted; without the stocks' timing facts it runs on the slowest asynchronous
  timing: [hw/flash-chips.md](hw/flash-chips.md).
- **Drivers choose by board data, never by the phone's name.** What must be fixed at compile time
  has to be the same on every board of an image, or boardgen refuses it.
- RAM-boot payloads and bare images are built per phone. The bootcore and the
  EEPROM always come from the destination phone.

[development.md](development.md#building-fw89)

### D92. The PMB8875 and PMB8876 phones have separate executables

The SGOLD phones have 8 or 16 MiB of RAM and share the `sgold` image. Their start-up, DSP and
flash layout differ from SGOLD2. [sgold-port.md](sgold-port.md)

### D117. SGOLD and SGOLD2 images are the same wherever the hardware allows

Every feature, service, log and safety mechanism is in both families, and new work lands on both. What a
phone's stock does with the hardware is done the same way on it; what no phone has confirmed yet stays on
and visible, and the documents and the log name it.
What the SGOLD hardware or its stock makes impossible, and what isn't done yet, is listed with its
reason in [sgold-parity.md](sgold-parity.md).

### D69. The S68 is a board of its own, in the S75's image

`boards/s68.toml` describes it, and it shares the 132x176 image with the S75 (D84): an ELKA phone like
the EL71 with the S75's screen size. What follows from its hardware
([hw/board-s68.md](hw/board-s68.md)):

- No card slot: the overlay has no `[card]`, and nothing touches the card controller.
- Keys follow the stock key codes (D20). There is no music key; the app switcher is the side key with
  code 0x14, play/pause the one with 0x15.
- Its own panel driver (`platform/display/l2f50333t.c`) sends the stock's set-up bytes and timing.
- hal/rf uses the stock S68's HD155165BP values (board-s68 facts 73–77).
- Audio routes and volume steps come from the stock S68's own routing script (D85). A RAM boot allows
  only the stock S68's PMIC values, and refuses the headset, whose values no stock trace shows.
- The DSP stream is the S75's, and so is the personality used with it.
- `/data` is sieffs in the ELKA layout with the id counts of the S68's drive table, the S75's.

### D218. The C81 is the third phone of the image sgold2-132x176

The C81 has the S68's flash map and mostly the S75's hardware, so it shares their image and install files
and is recognised at start. Its board file states what no C81 has shown yet
([board-c81.md](hw/board-c81.md)). It shares both S75 exceptions, with the same code
and with the same limits: the learned crystal correction is saved in EEFULL (D137), and a Spansion chip's
protected sectors are unprotected by their volatile bit alone (D38). On both phones that includes all of
FW89's own disk, whose border decides which sectors these are, so that Erase drives and Drive sizes work
on a chip that starts fully protected.

### D220. One application firmware per hardware target

Each shared flash image includes diagnostic commands, NSH, stack guards, ADB and the complete
application feature set for its hardware. The kit, updater, SDK and emulator use the same image,
packages and layout. The firmware set builds each shared target once. RAM boot, bare metal and
bring-up shells remain distinct targets with their own memory and flash safety limits.
See [development](development.md#firmware-configuration) and [ADB](adb.md).

### D221. One inventory coordinates firmware and application updates

The Store checks the entire release against the installed records before downloading
payloads. The JSON inventory pins a separate export table needed only when the
core changes. Buffered HTTP responses can use gzip. The phone caches the approved
inventory by digest across the restart and defers relinking the old records it
will replace. The user can stream the packages or download and verify all of them
on disk before installation. The core keeps its own updater. Packages use the existing
apps area and use the linker's relocation streams at the final flash location. One
SDK number covers public and internal exports. Application versions remain independent.
The installer records consent and intentional uninstalls separately in
`fw89var/updates`. Compressed ZIP packages include a block checksum table and
prelinked `.bin` modules. The Store checks each block before it reaches flash. An update file names its
firmware's SDK, so that the phone can ask before it goes back to an older one. See [system updates](system-updates.md).

### D95. Every flash image answers the bootcore's service hook

The bootcore starts a flasher's loader only when the firmware in the slot returns the phone's boot
key. Every flash image has that hook in its first erase block, with no need of RAM or start-up
state. **An image without it locks out every keyless flasher.** Files are written upwards, so an
interrupted install stays recoverable. Drivers that carry a phone's key are private.
[hw/uart-boot.md](hw/uart-boot.md) facts 20–31

### D212. The SGOLD phones' start sector is a piece of its own that no build changes

Their calibration and partition tables lie between the sector the bootcore starts and the 5.75 MiB the
firmware needs, and no other place on all 16 phones holds it in one run. With changes confined to the body, a version
is one file, an update no longer erases the sector that holds the cable's way in, and a cut write
ends in a phone that switches off instead of one that runs half a firmware. The price is a contract
between two pieces of different age, so it is small, has numbers on both sides, and the Start's hash is
committed: changing it means every phone has to be written once more. [sgold-start.md](sgold-start.md)

### D47. Time follows the STM; every RAM-boot session can end without a battery pull

The tick never assumes a peripheral clock: GPTU0's rate is measured against the STM at start, and
system time follows the STM, any number of ticks per interrupt, because on an EL71 GPTU0's reload
period was a quarter of the expected one ([hw/timers.md](hw/timers.md) facts 9–11). A bare payload
stops serving PM_WADOG after 20 heartbeats, and full FW89 ends with `fw89 poweroff` or END held on
the idle screen. An EL71 RAM boot puts GPIO 63, 112 and 17 (the flash and slider LED switches) at
the stock's rest state before the boost starts.

### D83. Flash images run hot code from SDRAM; every build checks for stack overflows

A flash image copies the code that profiling shows hot (video, sound, Java, interrupt entry,
`memcpy`) to SDRAM at start, about 250 KiB; D186 adds what the sound code calls. It is a list of
archive members in the linker script, `.sdram_text`.

Every build checks each thread's stack at a context switch (64 bytes in release, 256 in debug) and
stops the phone on an overflow. **A crash stops the phone.** See [logs.md](logs.md).
[architecture.md](architecture.md)

### D89. RAM-boot images page optional libraries from `fw89.img` on the card

In a RAM boot, once a card with the running payload as `/card/fw89.img` is mounted, the code and
read-only data of built-in codecs, fonts and other optional parts move out of RAM into a
1 MiB pool of 4 KiB frames, filled on demand and checked by CRC. Everything needed for faults,
display, card, telephony and services stays resident. Without such a card everything stays in RAM. A
page that can't be loaded stops the phone (`PANIC paging:`), and `fw89.img` can't be written while
it is in use. See [paging.md](paging.md).

### D65. The SGOLD2 phones run at 208 MHz, with a cap the user can set

`hal_boot_early()` ends at 208 MHz, the stock EL71's mode; no peripheral clock, baud rate or flash
timing changes with it. The S75's stock never selects it, but the hardware runs it. Settings >
Processor caps the running clock at 208 (default), 104 or 52 MHz ("best effort"), switched the stock
EL71's way. SIM exchanges and dedicated or packet channels lift a 52 MHz cap to 104 while they last.
See [hw/clocks.md](hw/clocks.md) and [sleep.md](sleep.md); the SGOLD's rates:
[hw/sgold-s66-clocks.md](hw/sgold-s66-clocks.md).

### D70. Only the idle thread lowers the clock, to 6.5 MHz as the stock does

The idle thread waits at the lowest level that every request allows (6.5, 52, 104 MHz or the running
clock) and is back at the running clock before any handler runs. Services ask for a minimum idle
level (`platform/cpu.h`, not in the SDK); a camped layer 1 and the UI hold nothing. A running DMA
channel forbids the 6.5 MHz level, whose SDRAM is in self-refresh. NuttX's PM framework isn't used:
it decides over seconds, the stock at every idle entry. `fw89 governor on|off` switches it at run
time. See [sleep.md](sleep.md).

### D86. The phone sleeps through the SCCU as the stock does, with the radio on or off

Below 6.5 MHz the idle thread enters the SCCU deep sleep, with the stock's sequence and values, only
when every client (the PMIC watchdog, the OS timers, layer 1) leaves more than 8 frames (the stock: 8 or more). The stock is
matched in everything, including no sleep with a cable on the connector. Kept without a stock
counterpart: a sleep ends 200 ms before the watchdog lease (D34) would run out, and the time across
a sleep is measured rather than assumed, because whether the STM stops on a phone is unknown. With
layer 1 off, platform/cpu runs the TPU's frame timer in its place, which the stock never does; an
active layer 1 always keeps its veto, and no sleep goes past the watchdog's 2.2 s. RAM-booted debug
images don't sleep. Design, remaining differences and open phone checks: [sleep.md](sleep.md).

### D187. Layer 1's IDLE is left out while a player is on

As in the stock. IDLE wakes a DSP that nothing holds; sent to a running player it could end the PCM requests
for good. [hw/dsp-boot.md](hw/dsp-boot.md) fact 31

### D189. Layer 1 runs five more frames after BB_OFF

The DSP ends the channel in its frame interrupts. Stopping them at once left it in a state that broke the music
playing. It makes switching the radio off up to 46 ms longer. [hw/gsm-l1-dsp.md](hw/gsm-l1-dsp.md)

## Flash and storage

### D8. FW89 lays out the flash itself; only BCORE, EELITE and EEFULL belong to the phone

Each board file defines FW89's flash map. The stock partition table, TEGIC and the language and
resource areas don't define FW89's regions. BCORE (the bootcore) and the EEPROM regions EELITE and
EEFULL are kept regions: never written, because the calibration and identity in them can't be
recreated. Only the owner allows an exception. There are two, both in EEFULL and saved the stock's
way at run time ([hw/eefull-write.md](hw/eefull-write.md)): the E71's AFC sub-range, 5436 +0x12
(D130), and the AFC learning's sums, 5439 +0x34, 16 bytes (D137), on the EL71, E71, S68, C81 and S75
(D132), never on the S66. FW89 reads its calibration from the kept regions.
`/data` is the phones' own file system, `/card` is FAT with long names, and paths are POSIX. Maps
and rules: [storage.md](storage.md).

### D38. What FW89 may do to a phone

These limits hold for every image and every hardware test:

- **Never write BCORE, EELITE or EEFULL, and never flash a full fullflash.** The one exception is
  two AFC fields of EEFULL, saved as the stock saves them (D130, D132, D137). Installs keep the
  bootcore, the EEPROM and the user volumes. A fullflash backup comes first, before a RAM boot too.
- **A RAM boot writes the flash only in the stock's FFS volumes** (`[[stock_ffs]]` of the board
  file) and those EEFULL fields. The NOR driver refuses or panics outside them,
  `tools/ramboot/check_flash_writes.py` fails a build that could do more, and the flash and OTP
  identification is one checked routine. Files that FW89 wrote stay on the phone. An
  update the user installs ends the RAM boot and writes more (D147).
- **A RAM boot writes the PMIC only with values the stock writes for that PMIC identification,** and
  never charges. Every identification is accepted; values that differ by type come from one table.
- **Protection bits:** on the Spansion dies of the S75, the C81 and the CF75 FW89 may clear a sector's
  volatile DYB, and no other:
  - of the stock's volumes and of FW89's own disk at mount, and of the disk that Erase drives or Drive
    sizes is about to make, also outside the stock's volumes;
  - of an apps sector, a sector of the crash log (EXIT, D101) or a sector an update writes (D147), only
    around each write to it (then set again).

  Never one of BCORE, EELITE or EEFULL. PPBs, lock registers, the password and the OTP are never
  written: with a sector that stays protected nothing is erased.
- **A step whose worst case is worse than "take the battery out and the phone is as before"** is
  done only when the owner asks for it knowing the risk. The FFS, the card and transmitting are
  allowed.
- **Radio:** every image transmits by default. Transmit is refused at every start when neither the
  OTP nor the EEPROM gives the phone's own IMEI, or its calibration is incomplete. The IMEI is never
  changed.

**S68 radio.** Use the [HD155165BP window and calibration](hw/board-s68.md#hd155165bp-and-pf08143b-v52)
for the S68. Its stock AM loop callbacks do nothing, so requiring block 27 would reject a complete
S68 calibration. Keep that requirement on HD155153NP and Bright. Limit the S68 to one GMSK uplink
slot on GSM 900, DCS or PCS, checking the ramp choices before allowing access. Drive TXONPA from
the TPU and force it low when the radio stops.

Details: [ramboot.md](ramboot.md), [install.md](install.md), [hw/pmic.md](hw/pmic.md) facts 24–36,
[hw/s75-flash-boot.md](hw/s75-flash-boot.md), [hw/imei.md](hw/imei.md), [gsm.md](gsm.md).

### D67. `/data` is the phone's own file system, through sieffs

FW89 reads and writes the Siemens FFS in the stock's format and order of flash operations, so the
stock firmware and FW89 can use the same volumes, small files cost bytes instead of an erase block,
and the EL71's program regions are respected by the layout itself. The driver keeps the conditions
the stock firmware checks at boot. See [storage.md](storage.md#sieffs-the-phones-own-file-system).

### D68. sieffs is the only file system on `/data`; the image's own files are on `/rom`

An installed image mounts the stock's three volumes in place, or FW89's one volume over the whole
data region. An entirely erased region is formatted; any other content that isn't recognised is
neither mounted nor written. FW89's own files (the MIDP classes, the icon packs) are read where they are
in the flash, so nothing is copied to `/data` at start: from their packages (D153), or in a RAM boot,
which has none, from a ROMFS on `/rom` in the image. See
[storage.md](storage.md#file-systems).

### D136. Flash map 5: fw, one apps area, `/data`; no migration from older maps

The NewSGold maps have no regions for stock data or the crash log: the image carries the stock data
(D124) and the crash writer uses EXIT (D101). A phone with an older map is reflashed with the core
and the apps file together, or with the kit's `_Full_` file; `/data` isn't moved. Tools refuse
images with the older header version. `[flash] image_into_apps` lets the EL71's and E71's image run
past the fw region. Where `/data` starts is the user's choice ([D154](#d154-the-user-chooses-how-much-flash-applications-get)). See
[storage.md](storage.md#flash-maps-of-the-newsgold-phones).

### D110. An SGOLD flash whose layout doesn't match is not touched, and the UI still starts

A sector map is used only when the phone's own partition table lists exactly its blocks and none
lies in FW89's windows. This is the only gate on writing an SGOLD phone's flash. Otherwise nothing
in flash is mounted or written, the NOR guard stays closed, the reason is logged, and `/data`,
`/cache` and `/config` are RAM file systems: the phone works and nothing persists. See
[storage.md](storage.md#flash-maps-of-the-sgold-phones).

### D113. FW89's own files live under `/data/fw89var` only

Logs, settings, record stores, caches, bonds, telephony and message state and marker files are all
there, on every board, and nothing of FW89's is on `/cache`, `/config` or elsewhere on `/data`. The
user's folders stay where the user sees them, and FW89 creates only the ones it needs. Files shows
the folder like any other. Two exceptions, both in `/card/fw89var/logs`: the system log while
`/data` isn't mounted, and the results of the debug benchmarks. The lint rule `fw89var-path` keeps
the path in one place. See [storage.md](storage.md#fw89s-own-files).

### D96. Erase drives is on every installed image

Settings → Storage → Erase drives turns the data region into one empty FW89 volume, after a
confirmation. Nothing is erased unless every volume unmounts, and never a chip-protected block or
one that shares a read-while-write partition with code FW89 runs. Installed packages survive. RAM
boots don't have it: they write only the stock volumes. SGOLD2 phones don't offer it at start,
because they format an erased region without a question (D125). See [storage.md](storage.md#erase-drives).

### D125. A drive whose last format was cut stays read-only until the user decides

FW89 never formats a stock volume without the user's yes. Such a drive mounts empty and read-only;
once a boot the UI asks **Format** or **Not now**, and Settings → Storage offers it again. A drive
that is read-only for another reason isn't offered. On SGOLD the question comes only if every block
of the volume but at most one has its label and none has a finished header; after any other cut the
next start offers the setup with one empty drive. An entirely erased region holds nothing to ask
about: NewSGold phones format it at the first start, in the UI and not at the mount, because that takes
minutes on a chip without a blank check, and a black screen for so long looks like a dead phone. See
[storage.md](storage.md#a-format-that-was-cut).

### D134. A format skips a block only when its erase is known to have completed

An erase cut by a power loss can leave cells that read FF but aren't erased. A blank-looking block
is therefore skipped only if the chip's blank check passes it (command set 0x0200: EL71, E71, S68)
or FW89 erased it itself just before in the same power-on. Every other block is erased first, so an
S75 formats an erased region slowly. Emulator tests start with an empty formatted `/data` made on
the host. See [hw/nor-flash.md](hw/nor-flash.md#skipping-erased-blocks) and
[storage.md](storage.md#tests).

### D154. The user chooses how much flash applications get

Settings → Storage → Erase drives offers the sizes of the application
area and of the drive that fit the phone, on the NewSGold and SGOLD phones alike.

- **Erase drives erases `/data`,** also when only the application area grows. Changing the sizes without
  that is [D155](#d155-the-sizes-can-change-without-losing-a-file).
- **Installed packages stay.** If they don't fit the size, the phone says so and changes nothing.
- **With the stock's volumes the application area gets what they leave unused,** without a question: no
  file is touched.
- **The border isn't stored.** It follows from the volumes' labels and, without any, from what is
  installed, so no setting can disagree with the flash. An erase goes from the top down for the same
  reason: a cut of power leaves the labels that show the old border until last.
- **The guard of the NOR driver opens for the border found,** not for the largest drive. It is closed
  until the storage has checked the border against the board's limits and the chip's partitions.
- **The default is 16 MiB for applications on every SGOLD2 phone, and no less is offered.** The default
  packages with the browser fill more than half of it. A phone with a smaller area keeps it and can
  enlarge it.
- **PC files may cover the area up to the default border,** the same for every phone, and end after the
  last block in use. They never reach a stock volume, but writing one by cable overwrites the start of
  FW89's own drive on a phone whose application area is smaller. Records above the file's end stay; a
  stamp in every record tells which copy of a package belongs to the file that was flashed last.
- **The steps are the chip's partitions,** 8 MiB on the EL71, E71 and S68 and 2 MiB on the S75 and SGOLD:
  a border inside one would stop code while `/data` is written.
- **The SGOLD layouts B have 11.375 MiB at least**, so that the default packages fit
  with Agave and FFmpeg. FW89's disk is 13.875 MiB there, more than the C75's stock volumes. A phone of these can't
  install those two itself, so they come in a file for the cable, for the part of the area behind the firmware.
  Its records get numbers from the clock, above any the phone gave: the file covers a part of the area
  only, and an older copy elsewhere must lose.

Details: [storage.md](storage.md#the-border-between-the-apps-area-and-data),
[apps-store.md](apps-store.md#the-apps-area).

### D155. The sizes can change without losing a file

Settings → Storage → Drive sizes moves the border of
[D154](#d154-the-user-chooses-how-much-flash-applications-get) and keeps files and packages.

- **Only for FW89's own disk.** The stock's three volumes stay where the stock looks for them; a phone
  that has them needs Erase drives once.
- **Blocks are moved, not files.** That needs no room for a copy of the files, and nothing new in
  sieffs: the copy uses the states of its reclaim, which every mount can finish.
- **No setting and no journal** say how far it got. A mark in one block of a partition decides whose it
  is, so that a cut of power finds the old border or the new one and never half a partition.
- **What doesn't fit is refused before anything moves,** files as well as packages.
- The screen still asks for a backup: a flash chip that fails during the move is not a cut of power.

Details: [storage.md](storage.md#moving-it-without-losing-files).

### D166. The phone's drives stay ones the stock can read, also after a cut or a full disk

- **A stock operation that a cut interrupted is finished at the mount** when the file tree proves what is
  missing. Otherwise the drive stays read-only, and nothing is written.
- **Three quarters of the stock's own reserve stay free** on `/data`: with less, the stock stops at its next
  start. A drive that small isn't one of its own and has no such limit.
- **After a time-out no command goes to the flash chip** until it says it is ready: it may still be at work,
  and then status words would be read as data.
- **A data program admits readers between confirm and verification.** A reader in another
  partition can copy straight away. In the same partition the chip must support program suspend
  and the whole target block stays excluded. One bounded copy per command keeps the writer moving.
  The write call owns the block until readback and relock, including while the CPU runs other tasks.
- **Erase suspend stays off by default** pending hardware validation. With `erase_suspend`
  enabled and PRI support, a different block in the same partition can be read or programmed
  during a pause. Only Intel permits a second pause for a read during that program.
  Reads from other partitions need no erase suspend.
- Write-protected files are refused for writing, and deleted only after a dialog that says so.
- Below 256 KiB of room a notice appears, once until there are 512 KiB again.

Details: [storage.md](storage.md).

### D28. Files are replaced safely, and NuttX is changed only by small build-time patches

- A file FW89 rewrites goes through `lib/safefile`: write `<name>.tmp`, `fsync`, close, rename.
  Never `O_TRUNC` in place. A power cut then leaves the old file or the new one, and each format
  lets its reader tell a complete `.tmp` from a cut one
  ([storage.md](storage.md#updating-a-file-safely)).
- `rename()` never replaces a taken name (`EEXIST`), as on the phones' own firmware. Callers that
  mean "replace" remove the target first.
- The NuttX submodule is never modified. Small patches in `os/nuttx/patches/` are applied to the
  build copy in name order, without fuzz; each has a header with its reason and is listed in
  [development.md](development.md), and one that doesn't apply stops the build. This keeps NuttX
  replaceable (D4) and costs less than a copy of a whole component.

### D25. A memory card is present when it answers, not when the detect pin says so

FW89 powers and probes the card (CMD0, CMD8, ACMD41) at start and whenever `MMC_CD` changes in
either direction. A card that answers is mounted at `/card`, one that doesn't is unmounted. The
pin's polarity is used only for the log. The stock never reads the pin either, and the EL71's works
only while the card has power. [hw/mmci.md](hw/mmci.md)

### D32. The memory card: probe decides presence, storaged owns mounting

Card-detect polarity, and whether detect needs card power, are board data (`[card]` in
`boards/*.toml`). Presence is decided by probing (D25). `services/storaged` alone probes and mounts,
at boot, at each detect edge and when a card stops answering, and publishes `BUS_TOPIC_STORAGE`; the
UI's card status comes from those events. An SD card rated for it runs at 24 MHz only after sector
zero read the same at 12 and 24 MHz; a mismatch or transfer error keeps 12 MHz until the next probe.
MMC stays at 12 MHz. Details: [hw/mmci.md](hw/mmci.md#sequence),
[storage.md](storage.md#memory-card).

### D44. MMC and RS-MMC cards use the stock's values

MMC, RS-MMC and MMCmobile cards work with byte and sector addressing: OCR 2.8–3.0 V, RCA 1, 200 kHz
set-up, at most 12 MHz, a 1-bit bus and no CMD6. Where FW89 differs from the stock (CMD8 first, the
sector-mode bit in CMD1, one EXT_CSD read on cards over 2 GB, a 10 ms poll for up to 1 s,
multi-block transfers) it only uses reads or arguments that a card ignores. Tested on QEMU's eMMC
model and with host tests. [hw/mmci.md](hw/mmci.md) facts 21–27.

### D109. The SGOLD phones' card: the stock's MMC sequence first, then SD

An MMC-only board (`card_mmc_only`: S66, S65, SP65, CX75, M75) identifies the card with the stock's sequence.
The one timing difference is 10 ms between CMD1 tries, so a card gets at least 0.5 s to power up. SD
identification follows only when CMD1 is never answered, because this controller can report an
ignored CMD8 as answered. Sector mode is accepted on both paths.

`/card` is written as each stock writes it, though the write path has run only in an emulator so far.
`CONFIG_FW89_CARD_READONLY` makes it read-only again; it is off in every image. See
[hw/sgold-s66-card.md](hw/sgold-s66-card.md#fw89-driver).

### D167. Settings formats the memory card, and its clock stops between accesses

- The layout is the SD Association's for the card's size. The partition table is cleared first and written
  last, so a cut leaves an empty card and never half a file system.
- The stock stops the card's clock after each command; FW89 100 ms after the last one, which spares a file
  copy thousands of switches.

Details: [storage.md](storage.md).

### D132. The stock EEPROM through the sieeeprom library

EELITE and EEFULL are read, and EEFULL's two fields written, through `third_party/sieeeprom` (MIT, both
the NSG and the SG layout, the stock's own rules; its `doc/format.md` has the sources). The host tools
use the same library, so the format exists once. `platform/power/eelite.c` is the reader's wrapper,
without libc, .data or .bss, because it must stay in the image's first erase block for the bootcore's
service hook. `platform/power/eefull_write.c` is the write policy:

- **Only two fields are ever written:** EEFULL 5436 +0x12 (D130) and 5439 +0x34, 16 bytes (D137). On the
  S75 only the second, on the S66 nothing. Any block of another number, version or size is refused.
  BCORE and EELITE are never written.
- A write is a new copy of the block in the stock's order, read back and checked, under the /data lock,
  so a power cut leaves a valid copy at every step
  ([hw/eefull-write.md](hw/eefull-write.md)). The HAL's window opens on the new record and the old
  copy's state word only. Nothing is written when the stock's mount would change something first or a
  needed byte isn't erased.
- **FW89 never calls `sieeeprom_reclaim` or `sieeeprom_repair`**, because they erase a 256 KiB EEFULL
  block. Without room a save fails with `-ENOSPC` until the stock reclaims at its next boot.

The IMEI cipher (EELITE 76, EEFULL 5009) stays in FW89: its shared Siemens
constants come from verified vendor resources or a supplied stock dump ([hw/imei.md](hw/imei.md)).

## Packages and updates

### D16. Apps see only the SDK; Java runs on phoneME's VM with FW89's own MIDP

Apps, built in or loaded, compile against `sdk/include/fw89` and POSIX and nothing else, so the same
API serves both and the build enforces the boundary (`tools/check_includes.py`). Java ME uses
phoneME's CLDC HotSpot VM on FW89's APIs with FW89's own MIDP 2.0 (D61), the VM family of the stock
firmware. See [../sdk/README.md](../sdk/README.md), [apps-store.md](apps-store.md) and
[java.md](java.md).

### D17. No stock Siemens ELFs (ElfPack, swilib)

FW89 doesn't run existing Siemens ELFs and keeps nothing for them: no foreign-SWI hook (the SVC
handler is NuttX's own), no drive-letter paths, and the module linker takes only FW89's own modules
built with the SDK.

### D43. Installed apps run in place from a reserved flash area

Code can't run from files on `/data` or the card, so an installed app is linked once for a fixed
place in a flash area of its own and runs there: opening is immediate and its code takes no RAM. The
area lies within ARM `BL` reach (32 MiB) of the core, so calls in both directions are direct;
boardgen and fw89img refuse a map that breaks this. The user can resize the area within
the board limits (D154, D155).
See [apps-store.md](apps-store.md).

### D111. Installed packages run in place from the apps area; an opened `.elf` runs from RAM

A module is one relocatable ARM `.elf`: a program, a UI app or a library. Opening a file links and
runs it from RAM; installing is a separate, asked-for step that puts it into the apps area. Imports
are by name, public structures carry versions, and calls are direct. There is no signing and no
permission prompt: a package runs with full rights. Every install, update or uninstall closes what
runs from the area first, since a write may move any module. The core and its packages are flashed
together, from one build. See [apps-store.md](apps-store.md) and [../sdk/guide.md](../sdk/guide.md).

A source project declares one app, bundled libraries and store metadata in `fw89.json`.
Ordinary projects need only the SDK build command. A port can supply custom commands
to produce modules while the SDK retains package creation and validation. All dependencies
ship with the project or FW89. This keeps automatic builds independent of a package registry.

A package carries optional App store fields in its format 2 manifest. Repeating
`description=` for each line keeps the key=value syntax and preserves paragraph breaks.
Listing text follows the member list so the phone can still preview the first KiB.

### D114. The phone writes only the parts of the apps area that share a partition with nothing else

A program or erase makes its whole read-while-write partition unreadable. The apps area is therefore
cut at partition boundaries: a part that shares its partition with code FW89 runs or with EELITE is
"flasher only", and one shared with a file system is left out. See
[apps-store.md](apps-store.md#pieces-what-the-phone-may-write).

### D115. The store is append-only page records with commit words

A record is written once, read back, checked and then committed; removing it writes a second word.
No index exists that could disagree with the records, and a power cut at any write leaves the old
module or the new one. State words have a program region of their own, as the EL71's chip requires.
Every relocation that a move or a new core can change is kept, so neither needs the `.elf` again.
See [apps-store.md](apps-store.md#the-record-format).

### D116. Only FW89's own apps install packages; Erase drives makes FW89's disk on every SGOLD phone

- `fw89/system/store.h` isn't exported to modules, so no package can install, uninstall or write the
  apps area. Files, the terminal and Settings do it, as a job with a progress dialog
  ([apps-store.md](apps-store.md#installing-updating-uninstalling)).
- On SGOLD, Erase drives formats FW89's own disk (`SGOLD_DISK` in boardgen) and leaves BCORE, the
  startup sector, EELITE, EEFULL, FW89's body, the stock partition tables and EXIT
  alone ([storage.md](storage.md#flash-maps-of-the-sgold-phones)).

### D131. Everything the phone doesn't need to boot, call and recover is a package

The core holds drivers, services, telephony, messages, the UI shell, Settings, Files, the terminal,
the store and the decoders for MP3, AAC-LC, AMR-NB and WAV. Other apps, FFmpeg, the Java VM, further
codecs and large fonts are packages in the apps area, which keeps the core inside its flash region and lets each part
be updated or removed. The image keeps a stub of each packaged app, so the menu works the same and
says "Not installed" when it is missing. RAM boots have no apps area.
Java, FFmpeg and Agave run from card packages where supported.
Codecs that few files need are libraries of the `codecs` package, so their code is in RAM only while
one plays. Music and Video share the Tremor decoder in `vorbisdec`, separate from AMR-WB
to keep the code loaded for each format small. HE-AAC ringtones are silent without the package and while the store writes. SGOLD keeps them in the image, because its packages have only
8 MiB. See [apps-store.md](apps-store.md#what-the-image-ships-as-packages).

### D133. The store keeps relocations as compact streams, and `/app` gives packages back

Kept relocations are ULEB128 streams grouped by import and target, with the addend left in the code
(record magic `FW89APP3`): FFmpeg's take 11 KiB instead of 409 KiB. From them the store rebuilds an
installable `.elf` or `.pkg89` as it is read, so any installed package can be copied to another
phone. See [apps-store.md](apps-store.md#relocation-streams).

### D144. The SDK gains what any app may need, and an app's own look stays in the app

The SDK supports file associations, a file picker,
boxes of a given width and measured texts in panels, and colour emoji as an installable library
drawn in all text of the UI. `fw89_open_file` refuses executable and package files and paths
under `/app/bin`. For data files it checks ready UI modules' extension declarations before the
built-in viewers. Module name order resolves ties. The store supplies the current declarations
on each open, so removing or updating an app needs no separate registration step.
TCP connections have write buffers (4 KB queued per connection, a pool of 96, callbacks
allocated as needed, 8 TCP and 8 UDP connections), because
without them `send()` on a non-blocking socket waits for the other side and can freeze the UI until
the watchdog switches the phone off. See [../sdk/README.md](../sdk/README.md).

### D152. What packages link to keeps its address

The functions the core exports have fixed slots in every image, so a
firmware update leaves the installed packages as they are instead of relinking them all, which takes
time and wears the flash.

- **Slots with room to spare, not a jump table:** the calls stay direct. A function that outgrows its
  slot gets a larger one when the change is merged, and the packages that call it are relinked. Until
  then a jump in the old one leads to it.
- **Sized slots in one place, not equal ones over the whole flash:** half of the functions are under 50
  bytes, and starts at a fixed step of a power of two would share a few cache sets.
- **Names and relocations stay in the records.** They let the store move a package, give it back as a
  file and relink it when a slot does change, for about 2 % of a package's size.
- **The store compares each import's address,** not a hash of all of them: a new export or a moved one
  concerns only the packages that call it.

Details: [apps-store.md](apps-store.md#fixed-slots).

### D153. An update rewrites little of the flash

Everything in an image keeps its address from one version to the next, so
that an update writes only the erase blocks with changes. A linker alone moves nearly everything with
every change: an update of the S75 wrote its whole 5.6 MB.

- **The places are in the repository** (`sdk/layout/`), not taken from an earlier build: a build needs
  nothing but the sources, and two machines make the same image.
- **They are recorded when a branch is merged,** from builds of every image. Branches place what is new by
  themselves, without an error or a manual step, and so don't conflict in these files.
- **What outgrows its place moves to a new one,** without a jump at the old: its callers change, but the
  call stays direct. Room to spare makes that rare, and new places share erase blocks. The slots of exported
  functions, the code in SDRAM and the initialized data have room of their own, since what lies behind them
  would move with them. The images are
  7–9 % larger for it, and take about 90 KB more RAM.
- **Data that grows is in packages:** Java's classes in `j2me`, the icon packs in `icons`, 1 MB that the
  core no longer carries and an update of the core doesn't touch.
- **A package that is installed already isn't written again:** the store compares, module by module
  ([apps-store.md](apps-store.md#installing-updating-uninstalling)).
- **A large package is updated in place,** only the blocks that differ, and its modules have fixed places
  too. A power cut in such an update leaves that package uninstalled, to install again; everything else
  stays. A journal could prevent that, for more writes and more code; the store made the same choice for
  a full area before.
- **What changes often is together** in a new layout, by the git history of its source.
- **Use free space in blocks already affected by an update** when placing new flash sections.
  Frequently edited or widely called functions get additional growth room. Shared literals keep
  offsets within eligible pools, and the translation index is split by catalog table. The save
  script measures actual image differences against the previous local save and estimates erases
  and programming work so the cost of these choices is visible.
- **The commit and the date are in the first block,** which changes anyway.
- Modules with large removals can opt into repacking when at least 8 KiB of sections disappear.
  This recovers scattered space at the cost of a larger write on the next update.
- **The linker still does the linking.** A tool prepares its inputs and its script and checks the result.

Details: [image-layout.md](image-layout.md).

### D204. No install files from a layout that isn't saved

The build enforces that the places of an image are recorded (D153).
`tools/kit.py` refuses to make install files otherwise, and `scripts/check.sh` fails on main. Use
`--unsaved-layout` for a branch build. See [image-layout.md](image-layout.md#recording-the-places)

### D93. Shared install files carry the vendor resources for each supported phone

The phone selects its resources at startup from the shared image. The build includes the DSP
stream, audio routes, MIDI bank and tables for each model (D124). Install files never contain
a backup, calibration or user data. Only an entirely blank data region may be formatted without
asking. [install.md](install.md), [s66-flasher.md](s66-flasher.md)

### D124. The stock's data is bundled at build time; FW89 doesn't read the phone's firmware

Every image and RAM payload carries the stock data it needs (DSP stream, NTC table, audio routing
script, MIDI bank, SRT tones), checked by hash at build time. Every model defaults
to the vendor assets listed in D1. Supplied backups are checked before use.
Still read at run time: the EEPROM
regions (calibration, the boot key), the stock FFS volumes, the SGOLD bootcore's model string at
A0000210, the flash samples of the bus timing check (contents unused), and the SGOLD partition table
that D110 checks. Format of the bundled index:
[../tools/fw89img/README.md](../tools/fw89img/README.md#stock-data-index).

### D147. Updates are written by a program of their own

FW89 runs in place from the flash an update replaces, so an `.upd89` file is written by the updater
(`os/updater`): it runs from RAM after FW89 has ended, with nothing left that could interrupt it, and
restarts the phone. It is not a mode of FW89 with everything stopped, because any call that was missed
would run code from a block being erased.

- **It may write the `fw` and apps regions, and nothing else,** also in a RAM boot, where that
  replaces the phone's firmware. Only the user's choice in the prompt starts it. The RAM image's own
  code stays unable to write there.
- **Every check comes before the first erase:** places, CRCs, the image's header and phone.
- **It reads the file where it lies,** card sectors or flash addresses, so the free RAM doesn't limit
  its size.
- **It has no texts:** FW89 draws its screens beforehand, in the user's language.
- **SGOLD phones get one file for all,** matched on the image and on the flash layout FW89 found, never
  on the phone's name. They end in a restart too, and a RAM boot can't install one: the stock's bytes
  for the way back are only kept by the cable install. Where FW89 can't read the battery, the prompt
  asks to charge it instead of refusing for good: a cut update is repaired by cable.

Details: [updates.md](updates.md).

## Power and charging

### D34. One owner for the PMIC; a leased watchdog; UTC time; the stock's switch-off

- Every PMIC access goes through `hal/pmic` under one lock, so shadowed registers and sequences
  can't interleave.
- PM_WADOG is served only under a lease (30 s for the start, then 5 s, renewed every 2.2 s by a
  priority 220 thread while every client has beaten in time). A client that waits for events is idle
  and is covered by its waiting input (10 s) and a ping every 3 min. A hang ends in a logged stop of
  the serving, and the PMIC switches the phone off ([hw/watchdog.md](hw/watchdog.md#fw89s-policy)).
- The RTC holds Unix seconds in UTC and drives the system clock; after a power loss the time is
  2026-12-06. FW89 never writes a valid counter at start ([hw/rtc.md](hw/rtc.md)).
- The battery is read with the phone's own calibration from EELITE block 67, read only.
- Switching off is the stock's sequence ([hw/pmic.md](hw/pmic.md#switching-off)). PMIC
  overtemperature switches the phone off. CHARGE_CONTROL bit 3 is never set, and `hal/pmic` refuses
  CHARGE_CONTROL writes except the charge current's own path.
- `hold=1` in the test config keeps the shutdown screen up instead of switching off.

### D42. SUPPLY_ENABLE_1 is written as the stock's whole value

RAM and flash images write only the stock's values: 0x0D (by PMIC type) at start and at switch-off,
and 0x1D from the SIM driver while a card is in use. A read-modify-write would give 0x3F, which the
stock never writes. [hw/pmic-stock-writes.md](hw/pmic-stock-writes.md)

### D45. powerd owns the backlight, the battery alerts and the start modes

powerd alone lights the screen (a key on a dark screen only lights it, except volume, play/pause and
END), dims to level 1 at the timeout and switches off 5 s later. The low alert comes at 10 % or
less. **Empty is decided by voltage only, never by the level:** 30 s at the idle cut-off without
load, or 10 s at any load at the board's floor (`cutoff_floor_mv`: EL71 3210, S75 3190, S68 3180
mV), against deep discharge and brown-outs. Whether the floor leaves enough margin for flash writes
on an aged cell needs hardware validation. The SGOLD phones have no alerts and no automatic
switch-off yet. A charge-only start boots no DSP until END is held, and removing the charger switches
off. Defaults: brightness 5, backlight 30 s, automatic key lock off.
How the level is estimated: D141. Rules and numbers: [powerd.md](powerd.md).

### D46. S75 verifies the flash LED switch before enabling the shared boost

VBOOST also feeds the camera flash LED, whose switch is the W2182's GPIO3. The boost may start only
after `hal_w2182_gpio_safe()` read GPIO3 back as an output driven low, in RAM and flash builds.
Otherwise the chip is powered down: a RAM boot has no display, and a flash build runs with the
backlight refused (-EPERM). RAM boots write only W2182 values traced from the stock, and hardware
probes are single-purpose HAL-test payloads from `os/bare/build.sh`'s `ram_suites` list. Before
writing the chip's registers 0x408–0x418 with other values, read GPIO3's pin function back again.
After startup, an explicit [flashlight](hw/torch-control.md) request can raise GPIO3 while
GPIO17 and GPIO18 remain low. The driver verifies the requested output before allowing
VBOOST. A mismatch cuts power to the LEDs. The display and torch share the converter,
and the panel lock excludes DIF transfers during W2182 access. The EL71 uses its own
steady switch on GPIO63. E71 and S68 have no flashlight. The flashlight stays on at
screen timeout and turns off at the low-battery alert, reset, update or switch-off.
Facts and tools: [hw/w2182.md](hw/w2182.md).

### D97. Charge-only mode uses the stock's power state, and every charge is logged

A charge-only start writes SUPPLY_ENABLE_1 = 0x0D and gates the clock of the unbooted DSP, as the
stock does; otherwise the PMIC's reset supplies stay on and eat into the charge. Because the charger
and the cable share the socket, powerd keeps a charging log on the phone in every build, a line a
minute while a charger is in ([powerd.md](powerd.md)).

### D98. Charging limits and fault handling

- FW89 makes the same register writes at the same thresholds, timers and conditions as that phone's
  stock, subject to the SGOLD2 regulation and fallback rules in D208.
- **Charging stays refused on a phone until its stock's inputs are decoded**
  (`power_charge_supported()`; `charging.enabled` in `boards/<b>.toml` switches a phone off again).
  Only a wall charger charges; USB and car kits are refused, though a PC's USB opens the disks on every
  phone (D145). RAM-boot images never charge.
- When the battery's measurement stops, charging goes on by the last reading for about two minutes, as
  each stock's does (facts 83–86).
- Stricter than the stock: a missing or failed temperature pauses charging, the guard (above 4250 mV for
  more than 10 checks) runs in every state, and a refused or failed write is a fault.
- A "none" from the PMIC stops the current at once, even if the charger is back by the next look.
- A phone's first charge is attended ([powerd.md](powerd.md#first-charge-on-hardware)). Facts:
  [hw/charging.md](hw/charging.md).

### D107. Charging is measured as the stock's AMC does, and PMIC events don't stop it

Pulses switch in the stock's 4.615 ms ticks from a hardware timer, and L and H are the lowest and
highest sample of a 700 ms cycle (30 s while stopped or full). The gauge follows the stock's
charging rules on the same L. The PMIC's battery-overvoltage, supply-short and unexpected-charging
events are only logged, as the stock does; the PMIC's own power-off, the guard and the deadline
protect the battery. FW89 samples densely in every mode, where a camped stock converts once per
paging block. **Charging tests on hardware stay paused until a bench check with a battery
simulator.** See [powerd.md](powerd.md) and
[hw/charging-overvoltage.md](hw/charging-overvoltage.md).

### D120. The SGOLD phones charge as their stock does; a supply that charges nothing keeps the alerts

One charging machine has two forms: `CHARGE_FORM_S66` swaps in the S66 stock's start, regulator
paths, pulse timing and pause. Only the boards in `R65_CHARGE_ENABLED` charge: all 16, each
with its stock's charging code run against FW89's and its PMIC access compared.
The temperature table comes from the stock dump at build time (SHA-256 checked), and a build without
it fails. On every phone a supply that charges nothing counts as no charger for the gauge, the
alerts and the switch-off. See [hw/sgold-s66-charging.md](hw/sgold-s66-charging.md).

### D121. In-pulse voltage limits the charge; the level shown rises for display only

With layer 1 running, a check's L is the lowest sample taken inside a pulse, as the camped stock's
mostly is. After the regulator, on every phone, an in-pulse H above 4250 mV stops the duty rising,
above 4280 lowers it by 5 a check, and above 4350 by H − 4280, at least 20; on the SGOLD2 phones the
pulses end at 4280 and D208 takes over. This came from an E71 the PMIC switched off for overvoltage; the PMIC's own threshold isn't known. For the same reason a
charge above 4100 mV stays pulsed on an open channel, where the stock changes to its on/off path.
While charging, the gauge itself rises as the stock's: its plug-in value by 1 a minute up to 80, 81
near the pulsed path's target, 100 at full (EL71 A01A7048, A01A3340, A01AB97C, A01A892C). The level
shown rises above it by an estimate (at most 2 % a minute, 99 until "full"), which the gauge, the
alerts and the regulation don't use. Not bench-checked. See [powerd.md](powerd.md).

The first reading at rest after a charge decides whether the battery is full. From 4100 mV
it is full. At a lower voltage the screen says "Charging" at the resting voltage's level through all the rounds, and the
gauge gets that level instead of 100. The stock shows 100 there. Only the display and the gauge use
the verdict. See [powerd.md](powerd.md), "Full, or only ended".

### D126. A start's first readings don't decide the session; a supply counts after 397 ms

The first 5 readings of a start without a supply can raise the gauge to their median, never lower
it, and no low alert comes meanwhile; the switch-off for a low battery at start needs their median,
not one reading. A charger or USB supply is reported after holding the stock's 397 ms, its removal
at once. The level is kept in `/data` across a restart and can only lower the one that the first
readings give, never raise it ([powerd.md](powerd.md)). Not bench-checked.

### D127. powerd runs above every thread but the watchdog's and does no file I/O itself

FW89's threads run under SCHED_FIFO without time slices, so a busy thread at powerd's own priority
would starve its heartbeat and switch the phone off. powerd and its battery sampler run at 215,
below the watchdog (220) only. Its file writes go through `powerd-io` at 80 (the console's `fw89 fs`
commands run at 80 too); a switch-off waits up to 6 s for that thread. `powerd-io` also reclaims
flash blocks while the screen is off and nothing plays. There is no priority inheritance, so no lock
powerd takes may be held across file I/O. See [powerd.md](powerd.md).

### D141. The battery level follows the battery: the stock's average, corrected by rested readings

On SGOLD2 the estimate goes through the stock's slew-limited average, and the capacity is measured every 60 s
(5 s at 10 or below) and only falls. A load's voltage drop is learned over 2 minutes and taken at
the end of them; a 30 mV step in one load's readings opens a new learning; a minute without load is
the rested voltage and corrects the offsets. So a heavy load at the start can't hold the level up
all session. The level may fall several points at once, as the stock's does. Not yet checked on a
phone. See [powerd.md](powerd.md#battery-gauge).

On SGOLD the displayed discharge level uses a five-reading median, a bounded correction for
load measured against the last rested window, and hysteresis at voltage steps. Protection uses
the uncompensated median so that smoothing cannot delay shutdown. See
[SGOLD battery protection](powerd.md#sgold-battery-protection).

### D179. The radio goes off first, and an empty battery waits less for it

At every switch-off the radio stops before Bluetooth and the files: the transmitter is the battery's heaviest
load. The network gets the stock's 5 s to answer the detach, but 2 s when the battery is empty, because every
burst until then may be the one that the battery collapses in, before the files are saved.

The empty voltage follows the middle one of the last three drops in transmit bursts. The stock takes the last
one, which lets a single wrong reading at the end of a call stay in force.

### D226. The phone's own switch-off cuts no file

A copy that is stopped halfway must remove its half file, and a package half written is an app lost. So
powerd waits up to 3 minutes for both, whoever asked for the switch-off or the restart, and nothing new
begins meanwhile. Files' work is cancelled, since the copy may take longer than the battery lasts; a change
to the packages ends, since it is short and its cancelling is no faster; only an update's downloads stop.
The user's own *Switch off* asks before it cancels what an app shows the progress of, and is refused while
packages change. See
[powerd.md](powerd.md#alerts-and-switch-off).

### D208. SGOLD2 phones end a charge with a steady current, not with pulses

The stock pulses the PMIC's own current to the end. The pulses' peak
stands 320 to 480 mV above the battery's resting voltage whatever the duty, so FW89's in-pulse limit
(D121) ended charges at 60 to 80 %, and without the limit the peak would reach 4.5 to 4.7 V, where EL71s
have switched off. So when H passes 4280 mV, the regulator says full, or a charge starts at 3900 mV or
more, FW89 programs 400 mA without pulses and above 4200 mV goes to 300, 150 and 0: the stock's own rule
for a USB supply. The current is never above the pulses' own, which the stock uses in the same state; its
average is, when the stock's regulator has thinned its pulses out (full at duty 20).

Nobody has measured that the PMIC keeps to a programmed current on a wall charger, so each plug-in tests
it: L with no current, at 150 and at 400 mA. 400 are only tried if the voltage found at 150 says they stay
below 4280 mV. If 150 mA lift the voltage by 170 mV, or 400 by next to nothing more, in up to four rounds,
the current isn't limited, and until the next plug-in the phone charges with pulses,
their in-pulse limit and the restart at 4000 mV. Only the charge
that found it ends instead if the pulses' peak would pass 4350 mV by the lift found. The test compares
currents of the same charger, not the steady lift with the pulses': a weak charger gives the same current
in both and would fail that.

After a charge shorter than 5 minutes whose battery is below the restart level within 30 minutes, the next
start waits for 80 mV less than 4000, so the steady path has no round a minute. Not after "not limited":
in a 6-hour model the hold-off left such a phone 5 to 30 points of charge below what it reached before. In
a model of two batteries the charge ends at 4.12 to 4.14 V at rest. Not bench-checked. The SGOLD phones
keep their regulator. See [powerd.md](powerd.md), "The steady path".

## Diagnostics and recovery

### D48. Debug commands run on their own thread, with stack checks

Debug commands run on a 32 KiB thread. Builds colour the stacks, assert when a 256-byte margin is
hit, and report a command that used more than three quarters of its stack. See
[debug-console.md](debug-console.md#stacks).

### D100. The debug console is NuttX's shell beside FW89's commands

Application images link `nshlib`. The command thread (D48) reads
the port, so AT and OBEX keep sharing it (D71). A line that starts with `fw89` or the bare name of an
FW89 command goes to FW89, everything else to one NSH session that lives for the whole run;
`nsh LINE` forces NSH. There is no `fw89` builtin in NSH, because builtins run as tasks of their own, off
the command thread. Left out of NSH: what can't be stopped without Ctrl-C (`top`, `watch`), what ends or
restarts FW89 behind powerd's back, raw memory access, formatting, network clients and users. See
[debug-console.md](debug-console.md#debug-commands).

### D101. Logs are files on /data; a crash is written to the stock's EXIT log

What the serial console shows goes through a RAM ring to `/data/fw89var/logs/dmesg.log`, without
blocking a thread or an interrupt, in firmware images. A crash writes a record in the
stock's format to the EXIT region, stops the phone, and becomes
`crash-<n>.log` at the next start. FW89's records are ones the stock accepts, and a panic never
erases flash. The log is for faults: a turn-off as asked, an empty battery and one taken out get no
record, though the stock writes one for each. SGOLD2 plays the
nine-note Moscow Metro turnstile melody through PM_RINGIN, so the crash sound needs neither the DSP nor
a running OS. A RAM boot has no crash writer. [logs.md](logs.md),
[hw/exit-crashlog.md](hw/exit-crashlog.md)

### D143. The phone's log leaves out what only tests read, and can be switched off

Key and charging lines that the emulator's tests need go to the serial console only. Developer →
Logging stops the system and charging logs, not the crash reports. The switch is a file, because the
log starts before the settings do. The log writer (priority 60) must stay above the store's job
(55): below a thread that polls the flash it could hold `/data`'s lock and never run.
[logs.md](logs.md)

### D158. A mark in the RTC says where the phone was when nothing could be written

A hang or a crash leaves a report in EXIT. A phone that stops on the bus or never wakes from deep sleep can
write nothing, and the PMIC then cuts the power. The RTC's ALARM register is the one free word that is
expected to outlive that, so it holds what the phone was doing, and the next start puts that into the Exit
log.

- **An alarm comes first.** While one is armed, or while the clock was never set, there is no mark.
- **The stock isn't disturbed:** to it, any value but its marker only says that the clock is set.
- **Not proven on a phone:** that the register survives the cut is known from the stock's code only.

Details: [logs.md](logs.md), [hw/rtc.md](hw/rtc.md) ("The mark").

### D180. After every start EXIT has room for a whole crash report, whatever /data does

A phone with a full, read-only or broken `/data` crashes most, and a lost crash report is worse than a
small risk to old ones. So a start rewrites a damaged or full EXIT, in this order of importance:

- The longest report fits afterwards, always.
- The newest records stay, unread crashes before read ones.
- A power cut loses nothing: the records are in `exit.sav` from before the erase until they are back.

Without that file the rewrite goes from RAM once the longest report no longer fits, where a cut in those
seconds loses the records. [logs.md](logs.md#where-a-panic-writes)

## Input and display

### D9. The UI's design is FW89's own; text is UTF-8

FW89 doesn't copy the Siemens look. Its fonts and icons are free and committed to the repository. Text
inside FW89 is UTF-8, and the fonts cover a broad part of Unicode with rare scripts left out to save
flash (`tools/fonts/fonts.toml`). A change of the look is tried in the mockup page and approved by the
owner before UI code is written. See [ui/README.md](ui/README.md).

### D229. The idle screen takes widget declarations from the installed UI modules

The layout stores a module name, widget ID and row count. The store already records which
modules are installed and ready. Reading their SDK declarations gives Settings and the idle
screen the same choices, even before first launch and after an update or removal. The UI
refreshes its catalogue after a store job. Linked image apps supply the same records directly.
The phone renders service data such as playback and alarms even when their apps are closed.
Other apps publish text on the UI thread. Copying it into RAM keeps callbacks and pointers
out of modules that can be unloaded, and keeps private messages out of the layout file.

### D230. FW89's icons are one set for both screens, in fonts

The phones look alike: every screen has Vinyl, drawn by FW89 pixel by pixel for every size. Its few levels of opacity
look good on the small screens too, because they are drawn and not the result of scaling.

- **Fonts, not a built-in icon pack:** they follow the text colour, need no memory and are there at the first frame,
  also while the store writes and in a RAM boot. The app pictures are one more font.
- Phosphor's names stay, as apps are built with them, and its drawings are the drafts of new icons.

Details: [ui/README.md](ui/README.md#icons).

### D20. Navigation: apps keep running, END goes to the idle screen, a switcher as XTask's

- Leaving an app keeps it running. END short: the idle screen from anywhere, nothing closed; on the
  idle screen, the Phone menu. END held: back one screen; on the idle screen it switches the phone off,
  but not while the keypad is locked. In a call END hangs up, and held it goes to the idle screen
  without hanging up. Behind the idle screen a call is ended by END too, whatever END is set to, and the
  status bar shows it. What END does elsewhere is a setting (D213).
- The switcher always lists the idle screen, plus running apps and open system screens such as
  the main menu and dialler. Dialogs and progress stay with their owner. The most recent task
  comes first and the second is selected when present. Its key pressed again switches, a digit goes to that one, END goes to the idle screen; `#`
  closes an app, held all the others after a question.
- Key roles follow the stock key codes, so a role is the same key on every phone, except the EL71's
  play/pause and music keys, which are swapped ([hw/keypad.md](hw/keypad.md) fact 19).
- Siemens phones have no `C` key, so nothing depends on one: the right softkey erases.
- GSM off is kept over restarts and also refuses emergency calls. *Restart* resets the phone as the
  stock does ([hw/watchdog.md](hw/watchdog.md)); it is unverified on real phones.

Details: [ui/README.md](ui/README.md#conventions).

### D21. The UI takes its look from the design tokens

Colours, sizes, type styles and timings are in [ui/tokens.json](ui/tokens.json), from which the
theme is generated (`tools/ui/gen_theme.py`), so that a rework of the look stays cheap. See
[ui/README.md](ui/README.md#look).

### D26. LVGL draws through FW89's own display API, not a NuttX LCD device

`display_flush_async()` in `platform/display.h` sends one flushed area with a completion callback:
no extra copy, and the API doesn't depend on the OS. `platform/` is compiled inside the NuttX build
by the chip's `Make.defs`, like `hal/`. The backlight has five levels, 8, 16, 28, 40 and 64 of the
PMIC's PWM; 64 is the stock's. Images read `fw89 <command>` lines from the serial console in
one command loop that every component adds to.
[hw/display.md](hw/display.md), [debug-console.md](debug-console.md)

### D27. Key events

- A key repeats after 500 ms, then every 150 ms (END doesn't); a long press is 700 ms for every key.
  END is ignored until its first release after power-on, since holding it is what starts the phone.
- `/dev/keys` returns whole `struct input_event` records; each open file has its own 32-entry queue,
  which drops its oldest event when full.
- Board files map roles to keys (D20). See [architecture.md](architecture.md) section 6, "Input".

### D31. The UI framework: keys by role, only the front screen built

Keys go to apps by role through the app manager (`ui/appmgr`), not through LVGL's groups. Only the
front screen exists as LVGL objects; a screen is rebuilt from its definition when it comes back to the
front, which keeps LVGL's heap small. Theme, icons, wallpaper and boot image are generated at build
time from the tokens and their sources ([development.md](development.md#the-uis-generated-files)).

### D35. Pixel fonts on the 132 × 176 screens

Anti-aliased text looks bad at that size. The compact density uses bitmap fonts at their native size, 1 bit per
pixel; the regular density keeps Noto. Softkey labels stay regular weight at 10 px so "Switch off"
fits. Faces, rules and licences:
[ui/README.md](ui/README.md#fonts-on-the-s75-pixel-fonts).

### D49. The idle screen and the main menu are system screens, not apps

They live in `ui/appmgr`. Going somewhere through them, or through the switcher, clears the app's
return links. The clock applies the time zone; the RTC stays in UTC. A user's wallpaper is fitted once
and kept as RGB565 ([ui/README.md](ui/README.md#look)).

### D52. Boot, shutdown and charging screens belong to the UI's system layer

They are in `ui/chrome/layer.c`, not in an app, because they must exist before and after any app runs.
Alerts raised while the boot screen is up are shown when it closes. "Battery low" appears at
most twice per low episode, five minutes apart, to avoid waking the screen repeatedly. The empty
alert and shutdown countdown remain separate. See
[ui/README.md](ui/README.md#power).

### D60. The multi-tap editor's keys are the stock's

The letter cycles are the EL71 firmware's own tables. FW89's own are the candidate
strip and the symbol sheet's order. A short `#` steps through the modes, `123` included, as the stock's; a
held `#` lists them. See
[ui/README.md](ui/README.md#multi-tap-editor).

### D102. The EL71/E71 image carries two panel drivers and picks one by the panel strap

The strap's type 3 is the Epson PD161971A, found in a prototype E71; other EL71s and E71s have the
JBT6K71 of the board file. It is chosen at run time because it is a module variant of the same phone
and one image serves both. A panel without a driver stops `display_init()` with `-ENODEV` and the
backlight stays off. The driver is host-tested only; its picture on hardware hasn't been seen.
[hw/display.md](hw/display.md) facts 77–87

### D139. Text input gives the stock's results for the same keys; the prediction is FW89's own

- Lookup and dictionaries come from 7cmOS and independently licensed word lists
  (`assets/t9/PROVENANCE`); no proprietary T9 engine or phone dictionary is used.
- It is off by default and only in prose editors (`fw89_prose_push`): file names, addresses and
  numbers keep multi-tap.
- Every editor, with T9 or without, answers a key as the stock does: case, the `#` cycle, the held keys,
  the symbol table's layout and the T9 word. What it looks like is FW89's. The facts:
  [ui/stock-t9.md](ui/stock-t9.md). Centre saves, where the stock opens its options.
- Next-word suggestions are FW89's own and always on with T9. They use only Down and Right, only with the
  cursor at the end of the text, where the stock's do nothing.
- The dictionaries are packages (`t9en`, `t9ru`) read in place from flash; without one the editor falls
  back to multi-tap. Format v3 shares Russian endings and shortens common word and paradigm
  codes. The editor also reads v2 while the packages are being updated. RAM builds without an apps area link the tables; the S66's have none.
- The next word follows from the text before the cursor, however that got there; at a sentence's start,
  in an empty text and after a word without pairs, the language's commonest words are offered.
- Only words typed and confirmed in a predictive editor are learned, never existing messages, though a
  pair may begin with a word that was there: 128 words and 128 pairs at most, saved when an editor
  leaves the screen, so a power loss while editing loses the latest.

See [ui/README.md](ui/README.md#predictive-text-t9).

### D148. Colour schemes are 7cmOS's

FW89 uses 7cmOS's tokens, resolver and `.7cscheme` files as they are, instead of a format of its own,
so one file works in both. FW89's own look is one more built-in scheme and stays the default.

- An installed scheme is shown on trial before it is kept, because its colours can hide the way back.
- Installed files are kept as they came: a token this firmware doesn't know survives an export.

Details: [ui/themes.md](ui/themes.md).

### D149. Icon packs are 7cmOS's

FW89 reads 7cmOS's `.7cicons` files as they are, like its colour schemes (D148). Its own icons stay
fonts: they follow the text colour and need no memory, and an icon a pack lacks is always there.

- **Four free sets come with FW89** (Fluent Emoji, Lucide, Pixelarticons, Tango), so that there is a
  choice without a file. They are `.7cicons` files in the default package `icons`: the same reader and lists
  as installed ones, and no copy in `/data` that a reset or an update must look after. Without the package
  the icons are FW89's.
- **They are chosen by licence first:** public domain, MIT, ISC, Apache-2.0, BSD or CC BY, checked in the
  set's own licence file at the vendored version. No brands' logos and nothing of a phone maker.
- **They hold only their screen's sizes,** which costs about 0.35 MB instead of 0.65 MB.
- 7cmOS's built-in packs aren't in FW89. A file that falls back on one gets FW89's icons.
- No trial before keeping, unlike a colour scheme: icons don't make the screen unreadable.
- `struct fw89_row` has a field for the app a row stands for, so the pictures are the firmware's and an
  app needs no call for them. Packages built with the structure before it still run.

Details: [ui/icon-packs.md](ui/icon-packs.md).

### D193. The automatic keypad lock comes under a notice too

As on the stock, a notice or an error on the idle screen doesn't keep the keys unlocked. A ringing call, an alarm
and an open editor do hold the lock off; it comes once the idle screen is back.
[powerd.md](powerd.md), [hw/keypad.md](hw/keypad.md)

### D211. The idle screen's keys are targets like the menu's places

They are stored with the menu, the softkeys as places 12 and 13 and the others as 14 to 31, and have the same picker.
What they do by default is an action target (`act:main-menu`, `act:dial:1`), so it can be chosen again. END is not
among them (D213), and holding a digit, `*` or `#` keeps its meaning whatever the press does. One key always keeps the
main menu: without it Settings could not be reached to undo the change. Speed dial, these keys and the main menu are
set in Settings, Keyboard (D171). [ui/README.md](ui/README.md#idle-screen-and-main-menu-keys)

### D222. The music key leads into Music and back; `*` and `#` switch inside it

- The music key does one thing everywhere: outside Music it shows Now playing, in Music it goes back to
  what was in front, from any screen. The stock's key shows and hides its player the same way
  ([hw/stock-media-player.md](hw/stock-media-player.md)). Ways that differ from it: it always shows Now
  playing, not the screen Music was left on, and playing from the idle screen doesn't open the player.
- `#` leads to the queue, as it switches the stock player between a song and its list; `*` to the
  library. Digits do nothing in Now playing: they choose entries in menus and lists.
- Now playing and the queue lie on the library's lists, at most one of each, so no key adds screens that
  Back would have to undo.
- A preset of the equalizer that wasn't confirmed never outlives its screen.

### D213. What the keys do is a setting, and some of it is not

- Every key that works on all screens has an action for a press and one for a hold, set in Settings →
  Keys; a softkey has one for the hold only, because its press is what the screen says. The defaults are
  per phone: a phone without a key for the switcher has it on END, and its idle screen's right softkey
  opens the Phone menu, which END doesn't reach there.
- Not settable: END and Send in a call and the volume keys' call volume; END held on the idle screen
  (off), on a phone that is off (on) and in the switcher; the locked keypad, where no key does
  anything, the media keys included. A phone can always be switched off, hung up and unlocked.
- A key acts on its release only if its hold does something, so the others stay as quick as they were
  and a MIDlet sees its softkeys held. An app gets no say: a key that did something else in one app would
  not be the user's any more.
- The switcher's look follows the screen: cards show too little on the small ones, which start with the
  list.

## Apps and notifications

### D50. Settings and About are apps. Notices stay outside the installed image

About shows the device, build and storage. To save installed space, `tools/licenses`
writes separate text files for the firmware and its packages in `build/<image>/notices/`.
It checks `THIRD_PARTY.md` and fails the build when a
vendored component has no licence file ([../tools/licenses/README.md](../tools/licenses/README.md)).
"Reset settings" resets the phone's settings and the wallpaper; files, the music library, the apps' own
settings and the time are kept.

### D51. Files works on POSIX paths and copies safely

Files starts at the drives or restores one of two panels. Each panel keeps one directory
listing. The foreground panel owns a single nine-cell preview page. A worker decodes images
and silent video frames from a snapshot of the paths. The same worker gathers file metadata
for size and date sorting. The UI can drop stale results on navigation. Clipboard entries
carry absolute source paths and individual copy or move intent. Paste checks a snapshot
of the queue before applying the normal conflict rules.

Files creates empty files exclusively and delegates text editing to Viewer. For MP3 tag edits
it streams a replacement, keeps unedited frames and audio intact and checks the original
again before the replacement takes its name as `fw89_file_update_commit` does it.

Copying, moving and deleting run on
their own thread with Cancel; a failed or cancelled copy leaves nothing behind, and a move whose source
can't be deleted keeps the copy and says so. "Same name" ignores case and accents. Times on
the card are local, as on a PC, and those on `/data` UTC. See [ui/README.md](ui/README.md#file-manager).

### D76. One small decoder per picture format, all behind one streaming scaler

libjpeg-turbo for JPEG, FW89's own for PNG (on tinfl), GIF, WBMP and ICO, stb_image for BMP, TGA and
PNM, SimpleWebP for WebP. Sizes and memory are checked before anything is allocated, and 1.5 MB must
stay free. Memory follows the shown picture, not the file, wherever a format can be streamed.
libjpeg-turbo because Siemens phones' own photos and progressive files must open; the smaller
decoders refuse them. Decoding runs below the UI's and powerd's priority. LVGL's decoders aren't
used: they decode whole pictures and `services/` may not include LVGL. [pictures.md](pictures.md)

### D79. The viewer opens any file, as text or hex, a screen at a time

Files opens every file that no other app takes in `apps/viewer`. The first 4 KB decide between text and
hex; an 8-bit text that isn't UTF-8 is taken as Windows-1251, the common case on these phones. The
viewer never reads the whole file: it lays out only the lines on the screen, and a line start is always
found within 4 KB. The price is that text without a line end for more than 2 KB is cut every 2 KB. Hex
rows are 4 bytes on both screens: there is no extra monospace font to fit 8 on the larger one. See
[ui/README.md](ui/README.md#viewer).

### D87. Files opens PDF Viewer and Archive Manager separately

Files launches the hidden PDF Viewer for PDFs and Archive Manager for archives and Create ZIP.
Each has its own package, screens and worker. PDF Viewer renders only the current page into a
screen-sized RGB565 buffer. Reflow with the UI's fonts keeps text readable on narrow screens.
Archive Manager groups ZIP paths into a read-only tree in memory and extracts a marked subset
by member index during one pass over the archive. The original archive stays on disk.
Archive Manager reads archives with a subset of libarchive. It writes the files itself to limit
the output, refuse links and require a new destination. Opening another archive doesn't end a job
that writes, only the user does. See [ui/README.md](ui/README.md#documents).

### D146. An error the user must know of stays until OK

`fw89_error()` shows a dialog in the system layer, not on a screen, because many failures arrive as
their screen or app closes. It is a call of its own, not a kind of toast, so each caller says whether
the user may miss the message. What stays a toast: [ui/README.md](ui/README.md#conventions), "Errors".

### D150. The UI rings, not the apps

Calls, messages and alarms ring from the UI's core, with one owner of the sound and the vibration
(`ui/sdk/sounds.c`), because an app can be closed, or in a package that isn't there. The Alarm app
only edits the list.

- **The ringtone is audiod's second player,** so the music's state survives a call untouched.
- **The alarm ignores the profile:** *Silent* for the night must not lose the morning's alarm.
- **Ringtones aren't part of a profile:** four profiles times three tones is more to set than anyone
  wants, and the volume is what differs between places.

Details: [ui/README.md](ui/README.md#sound-profiles), [audiod.md](audiod.md#ringing).

### D151. One list of apps, FW89's and Java's

Apps lists the installed FW89 apps and the Java programs together,
with information and Uninstall for both in its Options. Java has no list and no place in the menu:
it is the screen of the program that runs.

- **Why no Java list:** it would show the same programs with the same options a second time. Back
  from a program returns to where it was opened, Apps or Files.
- **Apps reads the jars itself:** Java is a package a phone may not have, and its programs can still
  be looked at and uninstalled.

Details: [ui/README.md](ui/README.md#apps), [java.md](java.md#the-programs-on-the-phone).

### D160. Copying onto a name that is taken asks first, and nothing is deleted before its copy is stored



- A folder onto a folder can be written into; then each file that exists in both places is replaced,
  skipped or kept beside the other, one by one or all.
- **Replacing** copies beside the old one, swaps the names and only then deletes it, since `rename()` never
  replaces ([D28](#d28-files-are-replaced-safely-and-nuttx-is-changed-only-by-small-build-time-patches)). If
  there is no room for both, the user is told before anything is deleted.
- **Back or the app switcher at the question stops the copy.** What is already copied into a folder stays.
- A move to the other drive deletes only originals whose copy is stored and that didn't change meanwhile.

Details: [ui/README.md](ui/README.md).

### D168. The alarm is the stock's, with ten of them and a safer end

An alarm starts a phone that is off through the RTC, rings, returns after a snooze and switches off again as
the stock's does ([hw/alarm-stock.md](hw/alarm-stock.md)). FW89 differs where the stock's way would lose
something or can't be known:

- **Ten alarms with names stay**, where the stock has one.
- **An empty battery doesn't ring.** A phone that the alarm starts below the empty voltage goes off again,
  and that alarm is lost.
- **A crash that an alarm falls into** ends in the alarm mode, since the RTC doesn't tell whether the phone
  was off. A restart that FW89 makes itself is a normal start.
- **The keys that are unknown in the stock's table** are taken to be the volume keys, play and music.
- **The slider does nothing to a ringing alarm**.
- **The SGOLD phones** have no start modes yet: the alarm starts them, and rings in a normal start.

Details: [ui/README.md](ui/README.md#alarm), [powerd.md](powerd.md).

### D169. The time zone is a region with today's rules, and the network counts more

The stock's regions have the summer time rules of 2003, many of them wrong now.

- **A region is a city**, with the rules of the build host's IANA tzdata; an update brings newer ones. A plain
  offset stays possible.
- **The network's offset is never added to.** Where it contradicts the region it holds until the network
  agrees with the region again; around a change of the clock a day's difference is no contradiction.
- **Choosing a region the network contradicts turns Automatic time off**, or the choice would be undone.
- **An hour that comes twice** means the first one, for alarms too, and one that is skipped is moved on.
- **A file's time is converted with the offset of its own day**, on the card as on the phone, not with that of
  now: a picture of January shows the same time in July, and what remembers files by their time doesn't
  take them for changed when summer time begins.

Details: [ui/README.md](ui/README.md#date-and-time), [storage.md](storage.md).

### D170. FW89 takes over the stock's alarm and region once, and writes nothing back

At its first start, while it has no settings and no alarms of its own, FW89 reads the stock's alarm file and
the region in EEFULL. It never writes either, so the stock keeps what it had. The stock's tone isn't taken
over. A region without a clear place today becomes its offset.

Details: [hw/alarm-stock.md](hw/alarm-stock.md#between-the-stock-and-fw89).

### D171. The main menu and speed dial open named targets, and Other has the rest

- **A place or a key stores a name** (`app:`, `java:`, `set:`, and `tel:` for speed dial), never a position, so
  it holds over updates. A target that isn't there is dimmed, says why, and comes back by itself.
- **Only what the user changed is stored**, so a new default reaches everyone who left that place alone.
- **`*` is always Other**: About, then by name every app of the image that the menu doesn't show. Packages
  and Java programs are in Apps instead, also while the menu shows them.
- **In the dialler digits are for numbers**: a held digit opens an app or a page only from the idle screen.
- Rows that act at once (Reset settings, Erase drives, Drive sizes) can't be targets.
- Reset settings clears the menu and the keys for apps and pages; phone numbers stay.

Details: [ui/README.md](ui/README.md#targets).

### D173. Reminders share the alarm's dialog and clock, and come after it

- Appointments and birthdays start a phone that is off, which then goes off again without a question.
- The Calendar hands its reminders to the UI, which keeps a copy: a reminder needs no app that runs.
- During a call a reminder waits 5 minutes; the stock dismisses it. Unanswered for 45 s it is a missed one.
- Reminder times come from a list, and a birthday has no actions such as a call.

See [ui/README.md](ui/README.md).

### D191. What wasn't read is kept on /data

Missed calls, alarms and reminders are told again at each start until their notice was closed. They are in one
small file on `/data`, written on a change only; the stock's marks are in the EEPROM, which FW89 doesn't write.
There is room for 16 alarms and reminders, and more are only counted. [ui/README.md](ui/README.md#missed)

### D192. After a time without power FW89 looks back three days

Alarms and reminders that were due meanwhile are told as missed, of a repeating one the last time only. Three
days cover a weekend with an empty battery; a longer list would say little. [ui/README.md](ui/README.md#missed)

### D196. A full calendar deletes past events only when asked

A new event in a full calendar offers to delete those that are over; repeating ones stay. Nothing is deleted
without that answer. [ui/README.md](ui/README.md#organizer-apps)

## Audio and DSP

### D10. The audio formats FW89 plays

MP3, AAC/M4A, WAV, AMR, FLAC and Ogg Vorbis, with their tags (ID3, MP4, Vorbis comments) and embedded
covers. These are the formats the decoder registry ([audiod-decoders.md](audiod-decoders.md)) and
`lib/tags` ([mediad.md](mediad.md)) have to serve.

### D11. Decoder selection follows the audio output

Local playback normally decodes on the ARM and queues PCM for the DSP (D182). Bluetooth SBC
can feed MP3 and AAC-LC directly from DSP decoders. The ARM also handles streams the DSP
cannot decode. See [decoder selection](audiod-decoders.md#the-registry).

### D12. The DSP always runs the stock startup stream, from the image's own copy

The stream sets up the command routes that the audio path and GSM depend on, so FW89 keeps it
instead of writing a replacement. It is copied from the supplied backup or the model's vendor index, checked by SHA-256
and built into every flash image and RAM payload, one per phone. A build without an
accepted stream for each of its phones fails. At run time the DSP boots only from that copy, after a
check of its records, hash and mask ID; the phone's own flash isn't read, because its contents can
differ from the owner's dump. A phone whose image carries no stream keeps the DSP off.
[dsp-manager.md](dsp-manager.md#the-stock-stream)

### D22. FW89's DSP code and commands stay in ranges the stock streams leave free

Code goes at P:1A5E–1FBF and command IDs come from 53–66, which both stock streams route to the mask
ROM's reject handler. PCM plays through the stock path at 32, 44.1 or 48 kHz, the three I2S clock
profiles; other rates are resampled first, except direct output (D108), which also plays 16–24 kHz.
OpenCORE decodes AMR-NB and AMR-WB with pitch prediction on the DSP when available. The mask
ROM's AMR decoder is unused. The same overlay assists AAC encoding with TNS autocorrelation.
[audiod-decoders.md](audiod-decoders.md)
[hw/dsp-memory-map.md](hw/dsp-memory-map.md)

### D23. FW89's DSP code is loaded after the stock stream's BRANCH

The stream's start code zeroes the free program RAM, so the order is: the stream's records, FW89's
data records, BRANCH, WRITE_PROG of the code, and the command routes last. Sources are assembled
with Teakra's teak-assembler (pinned) through `dsp/tools/dspasm.py`. Teakra's interpreter isn't
bit-exact with the TeakLite (40-bit accumulators against 36), so DSP routines are also tested in the
emulator. [dsp-toolchain.md](dsp-toolchain.md)

### D24. Vendored codecs build as ARM code at -O2 -fwrapv; C++ only for PacketVideo

ARM instead of Thumb and `-O2` instead of `-Os`, in images too: `-Os` saves 51 KB of flash but
costs AAC 20 %, AMR-WB 32 % and Vorbis 17–18 % more instructions. `-fwrapv` because the codecs rely
on signed overflow wrapping. PacketVideo's MP3 and AAC decoders are compiled as C++ without
exceptions, RTTI or a C++ runtime; this is an exception for vendored code only, FW89's own code
stays C (D5). [audiod-decoders.md](audiod-decoders.md#in-the-firmware-build)

### D29. The DSP boots at start; volume has 16 steps from the stock's gains

`fw89_main` boots the DSP in every build: after charge-only mode if the phone started in it, and at
the first sound in an SGOLD RAM image. A refused stream is logged and leaves audio unavailable,
nothing else. 4 s after its last use the DSP is told to idle, and its clock is stopped once it has, as the
stock does; when the screen goes off, at once.
Volume step 1 is mute; the gain of each step is what the stock's audio script writes (D85).
[dsp-manager.md](dsp-manager.md), [audiod.md](audiod.md#volume)

### D37. Images ship no audio files

A new installation's music library is empty: `flash` and `run` preload nothing, and existing user
files are left alone. Emulator tests that need tracks generate their own in their test directory.

### D39. audiod writes PCM above the UI's priority and buffers 2 s

audiod feeds the DSP at the source's rate family, resampled with SpeexDSP (fixed point, quality 4).
A reader thread with 256 KB of read-ahead and a 2 s PCM ring carry it through system stalls: 1.2 s
gives no underrun. Every PCM writer runs above the UI. Playback is gapless, the EQ has 5 bands and
flat bands cost nothing. Unplugging the headset pauses and moves the output to the loudspeaker.
[audiod.md](audiod.md)

### D41. mediad is a service that owns the music library and the play queue

It runs at priority 90, below the UI, indexes `/card`, `/data/music` and `/data/Sounds`, rescans
when the card changes and drives audiod without gaps. Apps read names and covers from its index and
cover files, so messages carry only ids. Closing Music pauses playback and keeps the queue. The
SDK's 15 volume steps map onto audiod's 0 to 20 with rounding. [mediad.md](mediad.md#the-service)

### D55. FLAC runs on the DSP on the EL71 and E71, in 64-sample commands

`flac-dsp` decodes up to 16-bit FLAC bit-exactly with dr_flac, which stays the fallback and the
decoder of the S75 and S68: there the needed XRAM isn't verified as free during modem activity. A
DSP command blocks the stock's PCM interrupt, so one command decodes 64 samples: back-to-back
128-sample commands made the stock player replay its output ring (23 replays in 24 plays, 0 in 96
with 64). Frames that arrive while GSM claims the XRAM or the staging words go to dr_flac. Measured
in the emulator only. [audiod-decoders.md](audiod-decoders.md#flac-on-the-dsp)

### D75. MIDI plays on the DSP's own synth with the stock's instrument bank

`lib/midi` turns the MIDI file into the synth's records and `platform/dsp/midi.c` follows the
stock's start, download, frame and stop sequences. The bank is Siemens data: bundled at build time
from the backup or vendor index and never looked for in the phone's flash. The synth
and PCM share the DSP's audio path, so only one sounds at a time, and MIDI stands aside while a call
claims the DSP's XRAM (a call with MIDI was never traced). [audiod.md](audiod.md#midi),
[hw/dsp-midi.md](hw/dsp-midi.md)

### D85. Audio routing runs the stock's audio script through FW89's own interpreter

The script holds more scenarios than could be tabulated from traces. It is Siemens data like the DSP
stream (D12). The build checks the SHA-256 of the script from the supplied backup or
the model's vendor index. The interpreter is FW89's own code, written from the facts. All of the script's PMIC
writes go through `hal_pmic_script_write()`, so the PMIC keeps one owner.
[audiod.md](audiod.md#routing),
[hw/audio-scripts.md](hw/audio-scripts.md#fw89)

### D91. audiod owns the audio of a connected call

While a call is connected audiod stops playback, drops pending media and refuses new audio requests.
It releases PCM or MIDI before it opens the handset route, and closes that route before playback can
start again; hold, release, radio off and shutdown close it too. No call profile has been validated
for headsets, the loudspeaker or the S68, and speech on hardware is unverified.
[audiod.md](audiod.md#bus-api)

### D103. The key click is the PMIC's key-click generator, as in the stock

A key click is the stock's three PMIC writes (`hal_pmic_key_click()`, called by audiod for
`AUDIOD_BEEP_KEY`), so it needs no DSP and works during a call. It has no level of its own; key
tones at level 0 silence it. An output without a generator (`-ENOTSUP`) plays the software beep.
Values: [hw/pmic.md](hw/pmic.md) facts 39, 42 and 44.

### D104. MONO/STEREO_CONTROL bit 2 holds CAPCOM1 CC5 on PM_RINGIN, as in the stock

While an audio-routing script has bit 2 set in MONO_CONTROL or STEREO_CONTROL, the route callback
holds the stock's PWM pair: CAPCOM1's timer at the rest period (51.2 ms) and CC5 on PM_RINGIN
without a compare, so the line stays low. The last write that clears bit 2 stops the timer and
restores the pin. The SRT ringer (D105) changes the period per note through the same primitive,
`hal/ringin.h` ([hw/audio-scripts.md](hw/audio-scripts.md) facts 51, 63; [hw/srt.md](hw/srt.md) fact
22).

### D105. The stock's SRT tones are played by a player that follows the stock's

`lib/srt` reproduces the stock player's parser, note lengths, loops and PMIC write order, because
the tones are the phone's own sounds and the stock's timing is the reference. The 42 tones are
verified by hash and bundled from the model's stock resources or supplied backup. They can be
ringtones, and `.srt` files play in Music and Files.
A call's own tones (ringing, waiting, busy, failed) are FW89's streams with the stock's
frequencies and causes; the one after a call sounds where the call was heard. The ringer's pitch can
only be checked on a phone. Vibration notes go to powerd, which owns the motor for all users. [hw/srt.md](hw/srt.md), [hw/vibra.md](hw/vibra.md)

### D106. Helix decodes MP3 and AAC-LC on the ARM; PacketVideo takes what Helix can't

Helix leaves more ARM time on the EL71, clearly for stereo AAC and with mixed results for MP3.
PacketVideo decodes HE-AAC, ADIF, other AAC variants and MPEG-2.5 MP3 (Helix needs a 12-bit sync
word), and stays as the control in `dsp-bench`. FW89 keeps its own framing, trimming and seeking.
[audiod-decoders.md](audiod-decoders.md#the-registry),
[measurements](dsp-phone-bench.md#which-decoder-leaves-more-arm-time)

### D108. MP3 synthesis runs on the DSP as long jobs from the stream's idle loop

Only the bitstream and Huffman decoding stay on the ARM (Helix); one job per granule does the rest
with interrupts enabled. Short commands for the same work cost more ARM time than they saved. It is
automatic on the EL71, E71, S75 and S68. The hook is written only over the expected stock words.
- **For a Bluetooth SBC headset only:** the phone's own outputs and video decode on the ARM (D182).
- **Direct output** keeps the PCM of a track on the DSP, with audiod's digital gain and the EQ
  applied there. Beeps, errors and GSM claims move the track to the ARM path at the same position.
- cx75_helix_decoder showed the approach but has no licence: nothing of it may be copied.

[mp3-dsp.md](mp3-dsp.md)

### D118. The S65 and S66 play MIDI on the 0602 DSP's synth; the bank is required at build time

`platform/dsp/sgold_midi.c` follows the stock's sequences with the stock's bank, as on SGOLD2 (D75).
The bundled S66 resources supply the bank when no backup is configured.
FW89 reads no audio data from the phone's flash at run time. There is no software synth: an output
without MIDI support refuses MIDI. Open: not measured on a phone, the stock's ringtone volume path
isn't traced, and MIDI during a call isn't handled specially. [audiod.md](audiod.md#sgold-s65s66),
[hw/sgold-s66-dsp.md](hw/sgold-s66-dsp.md)

### D122. AAC-LC synthesis runs as DSP jobs, like MP3

`aac-dsp` (ADTS) and `m4a-dsp` (MP4) send one job per frame and channel element. They share MP3's
worker, driver, direct output, GSM behaviour and fallbacks (D108), and are used on the same phones and
for the same outputs (D182). The DSP's PCM is bit-exact with the C model but not with Helix: a bounded
error (within 6 LSB, 78.5–79.0 dB against FFmpeg) was chosen because the DSP has no room for wider
tables.
[aac-dsp.md](aac-dsp.md)

### D123. A DSP that stops answering is reset and booted again

Three commands in a row unanswered (over all pipes or on one), a frame interrupt's command
unanswered for 60 ms, or no answer to PW_DOWN or after the clock comes back count as a hang. The
next power hold or command resets the DSP and loads the whole stream again; a hung DSP saved no
state, so FAST isn't used. PCM continues, MIDI pauses, layer 1 restarts and a call it carried drops.
After two synthesis timeouts without a successful job a codec stays on the ARM until the phone
restarts, which bounds repeated interruptions. A boot that fails leaves the DSP off.
Emulator-tested; not seen recovering on hardware. [dsp-manager.md](dsp-manager.md#hang-recovery)

### D157. The microphone records at 16 kHz, uncompressed by default

16 kHz, 16-bit mono everywhere. No
SGOLD2 phone's converter was found to give more. The stock's own apps record 8 kHz AMR.

- **Voice recorder writes PCM WAV** (32 KB a second), exactly what the converter gave. *Small files*, IMA
  ADPCM at the same 16 kHz (8 KB a second), is an option.
- **Videos have AAC at 16 kHz, 64 kbit/s.** It costs about one picture a second at 320 × 240.
- **SGOLD does the same** with a recorder of FW89's own in the DSP (D206).
- **Not proven on a phone:** the emulator can't show the real converter's bandwidth. If 16 kHz gives nothing
  there, 8 kHz is still in the driver.

Details: [hw/dsp-audio-el71.md](hw/dsp-audio-el71.md), "Microphone" and "To test on a phone".

### D182. The phone's own outputs decode on the ARM, with a queue of 232 ms

Direct output holds 25 ms on the DSP, so any thread above the output thread that ran longer was heard as a gap,
and each granule's ten transfers cost as much CPU as Helix. The ARM decodes instead and keeps 32 blocks ready
for the DSP's interrupt, as much as the stock's least. What the interrupt hasn't handed over is taken back for a
pause, a seek, another volume or a beep, so these are still heard at once. Video, games and single tones keep a
short queue. [audiod.md](audiod.md#the-outputs-queue)

### D183. FLAC for an SBC headset is decoded on the ARM

The DSP's FLAC jobs took more CPU (94–96 %) than decoding and filtering on the ARM (72–77 %).
[audiod.md](audiod.md#cpu)

### D184. A headset gets music 250 ms ahead, a video's sound not

The headset's own buffer then covers a stall of the radio or of the phone. A video's pictures follow the sound's
clock and would come late. [hw/bluetooth.md](hw/bluetooth.md)

### D185. A decoder gives way to the UI only when it gains nothing

It counts as overloaded after two windows of half a second in which it was busy, had little sound ready and
gained none; then every second window decodes below the UI. One busy window isn't enough: catching up after a
stall looks the same, and giving way then made the gap longer. [audiod.md](audiod.md)

### D186. What the sound code calls runs from SDRAM too

Semaphores, mutexes, the scheduler's switch, the DSP and Bluetooth drivers and Helix, about 170 KiB. With only
the player in RAM, the jumps between flash and SDRAM were 13 to 16 % of all time over SBC (D83).
[image-layout.md](image-layout.md)

### D188. A DSP that refuses everything has crashed, and a silent player is set up again

A crashed DSP clears the command flags without acting, so commands look refused, not unanswered as D123 expects.
After a refusal the driver sends a command that a live DSP always acknowledges. A DSP that answers but has asked
for no block for a second gets its player set up again, once until sound has run again.
[dsp-manager.md](dsp-manager.md#hang-recovery)

### D203. A call's sound route that fails to open is tried once more

The stock doesn't, and such a call stays silent. One more try after 300 ms covers a DSP that was
busy. More would only delay the log line that says why there is no sound. [audiod.md](audiod.md)

### D206. SGOLD phones record PCM through a routine of FW89's own in the DSP

The Voice recorder on SGOLD matches SGOLD2: WAV, the same quality menu (D157). AMR
sounds too poor, and a WAV of decoded AMR would gain nothing.

The DSP of these phones has only an AMR recorder, and their stocks use it. So FW89 loads 46 words into the
DSP for the time of a recording, which copy the converter's samples out.

- **At 16 kHz,** though no SGOLD stock runs its microphone faster than 8. The chip and the converter have the
  setting; the stock uses it for playback.
- **The stock's AMR recorder is the way back.** A tester always gets a recording, and the log says which kind.
- The DSP's IMA ADPCM recorder isn't used: *Small files* is encoded from the same samples as on SGOLD2.

Details: [hw/sgold-s66-dsp.md](hw/sgold-s66-dsp.md), "FW89's PCM recorder".

### D217. A folder played from Files is mediad's queue

`fw89_media_play_file` plays the file at once and makes the sound files beside it the queue, read from the
folder itself in Files' order. MIDI files, tones and files that aren't indexed are in it; the library
decides nothing about it and only lends its tags and covers. A folder and a library view replace each other
and share order, shuffle, repeat, gapless, skipping and saving. mediad keeps the names in RAM under ids of
their own (`MEDIAD_FILE`), and a tag or cover read for such a file is never written to the index or the
thumbnail pack.

## Camera and video

### D77. Videos play through FFmpeg's demuxers and video decoders, the sound through audiod

FFmpeg 9.1 covers every common container and codec in one library (LGPL-2.1-or-later, 8-bit and
without threads). audiod plays the sound as a feed, so volume, routing and calls work as for music,
and the sound is the clock: late pictures are dropped, sound never waits. Sound codecs audiod lacks
are decoded in the player by integer decoders only, because the ARM926 has no FPU. An open estimates
the memory first and refuses a video that would leave less than 1.5 MB free. All of FFmpeg's work
runs on the engine's own 64 KB stack: on the UI's 16 KB it overflowed into another thread's stack.
[video.md](video.md)

### D138. The camera driver is the siecamera library; FW89 encodes the pictures

`third_party/siecamera` (MIT) has the camera interface, the sensors and the pixel layout, reached
through a port in the HAL. The build gets sensor tables separately from verified stock
resources or a supplied backup. On S75 the HAL drives the W2182 under the display lock,
uses siecamera for the sensor and repacks the bridge output for the same picture readers.
The encoders are in `services/encode`. Photos are JPEG with Exif
(default 1280 × 1024, quality 80) or 24-bit BMP, at four of the stock's five sizes. A still's buffer
is separate from the preview's and freed after the picture; if the interface doesn't stop, the
buffer stays allocated and opens answer `-EBUSY` until it does, because the hardware may still write
to it. [camera.md](camera.md)

### D140. Videos are recorded as MPEG-4 Part 2 with AAC in fragmented MP4; Motion JPEG in AVI is the option

MPEG-4 Part 2 with PacketVideo's encoder is the fastest inter-frame codec found for the ARM926;
H.264 files are smaller but take two to three times as long to code. AVI uses IMA ADPCM. Both formats are synced every 2 s
(`FW89_RECORD_KEY_MS`), so a power cut or a full card loses about the last two seconds. 176 × 144 is
the default because phones are slow; the rate goes up to 15 fps and falls to what the phone manages,
with each picture at its own time. How many of them the screen shows is the owner's choice of a setting
(every, every 2nd, 4th or 8th; default every 2nd), as it costs rate. [video-recording.md](video-recording.md)

### D164. A late H.263 picture is shown, and its decoder gets the CPU's data TCM

- Every H.263 picture is needed for the next, so dropping out of the chain means a still picture until a key
  picture comes, often seconds. The player stays in the chain until it is 2 s late. Late pictures are
  shown when that costs little, and otherwise at least every 100 ms.
- The 8 KB of data TCM belong to the video decoder while it plays (`platform/fastmem.h`). They are tested each
  time they are taken; without them the decoder uses ordinary memory.
- Which rate the phone reaches is estimated from its logs, not shown: the emulator prices memory differently.

Details: [video.md](video.md).

### D210. The S75's camera chip makes the full-size JPEGs, and a photo that fails its check twice is an error

As on the stock: reading a 1280 × 1024 picture out of the chip and encoding it here takes seconds. BMP,
smaller sizes and zoomed photos are still read out. Each photo is checked to be new and whole and is taken
once more if not. After that the user is told, because a wrong picture saved without a word is worse than
none. [camera.md](camera.md)

### D214. On SGOLD every photo is the bridge's own JPEG, and videos are coded by the CPU

The bridges give no picture larger than the viewfinder's without coding it, so there is no BMP there and no
larger picture is scaled by FW89: the sizes are what the chip's whole-number division gives, a small one a
little larger than its name when zoomed. Videos are the same MP4 and AVI files as on SGOLD2, from the viewfinder's
pictures, although the stocks' bridges code them faster: those paths need another file writer for each chip and
can't be tried without a phone. [camera.md](camera.md#sgold)

### D215. FFmpeg is two packages

`ffmpeg` keeps the demuxers, H.264, MPEG-4 Part 2, H.263, VP8, MPEG-1/2 and the small codecs. `ffmpeg-extra`
holds HEVC, Theora, VP6 and AC-3, links to exactly one build of `ffmpeg`, and is opened only for a file that
needs it. EL71, E71, S75, S68 and C81 have both preinstalled; SGOLD phones get the second as a file beside the
install files. The apps area needs the room more than most owners need those formats.

## Java

### D61. phoneME's CLDC VM and FW89's MIDP 2.0

phoneME is GPL-2.0-only, with no Classpath exception, so an image with the VM is a GPL-2.0 work as a
whole. The VM ships in the `j2me` package and is the one exception to the rule excluding
GPL-2.0-only code from NuttX. The separate build notices and
[THIRD_PARTY.md](../THIRD_PARTY.md) say so. FW89's own code, its MIDP included, stays MIT. Every
build needs JDK 8 and the 32-bit host compilers. The phoneME Java package compresses MIDP classes
and bitmap fonts and calls the core's JPEG decoder. [java.md](java.md#licence)

### D72. Stopping a Java run: ask, then force, then refuse

A MIDlet gets `destroyApp()` for 1 s, then the VM is stopped at its next time slice within 2 s. A
run that misses both is in native code that doesn't return; ending its thread from outside would
leave the VM's locks and heap in an unknown state. So it keeps its memory, is reported stuck, and
every new run gets `-EBUSY` until it ends or the phone restarts. The VM's tick runs one priority
above the VM, or a computing Java thread would never see a stop. The UI shows a MIDlet's screen only
for a run it started. [java.md](java.md#stopping-a-program)

### D73. Each suite gets one maker's key codes, the Siemens set by default

MIDP leaves the soft keys' and joystick's codes to the phone, games compare them with their own
phone's, and the makers' sets overlap, so none serves all. javad scans the suite's classes before
the MIDlet is made, for the codes they compare with and the vendor APIs they name. A suite that
names the Siemens API and no other maker's gets the Siemens set whatever its code compares with.
`FW89-Keys` in the manifest or `.jad` overrides the choice. With the Siemens set a `GameCanvas` that
suppresses key events still gets every key, as on the stock S68.
[java-vendor-api.md](java-vendor-api.md#key-codes), [java-siemens-keys.md](java-siemens-keys.md)

### D74. A game for a smaller screen is centred at its own size and scaled up to fit

A canvas is shown in a window of the screen, black around it. By default a suite that never asks for
the canvas size is placed at the size of its first full frame; the user can fix a size or turn it
off per suite. A smaller window is enlarged with its aspect kept, nearest pixels: the blended filter
costs four times as much and is an option. The canvas keeps the game's size, so no game sees a
difference. javad scales while it writes the frame, because scaling in LVGL would give up the direct
send to the panel (D88). [java.md](java.md#screen-size)

### D78. Java drawing and PNG decoding are native, with the Java loops as their reference

Fills, lines, glyphs, blits, triangles, arcs and PNG decoding are C natives in the VM's library; the
Java classes keep the clipping, translation and argument checks. The Java loops they replaced stay
as the host twin (`test/host/java/fw89/midp/Native.java`), and `bench.jar`'s scene must hash the
same on the phone as on the JDK. A change to a native changes the twin with it.
[java.md](java.md#drawing-and-images)

### D80. The VM's dynamic compiler is on, without CSE, and methods with monitors stay interpreted

It makes CPU-bound Java about four times faster in the emulator. Common subexpression elimination
miscompiled two games and gains nothing; compiled monitors sometimes crashed the phone; neither
cause is known. Code written as data is made executable by `hal_code_sync()`, reached from services
through `cache_code_sync()`: the CP15 code stays in the chip port. `/data/fw89var/java/nojit` turns
the compiler off for the next runs. A MIDlet's heap needs one block, its native reserve only free
memory anywhere. [java.md](java.md#the-dynamic-compiler)

### D81. M3G is FW89's own: the scene in Java, vertices and pixels in C

Written from the JSR-184 specification (MIT), rasteriser included: no existing engine's licence fits
a GPL-2.0-only image, and the usable OpenGL rasterisers would need as much adapting as M3G's own.
The C side is fixed point, so the frames are bit-identical on the JDK and every phone, which is how
the tests judge them. All memory is the MIDlet's Java heap, so its end frees everything. The natives
check every array, index and rectangle; a call that doesn't fit draws nothing.
[java.md](java.md#m3g-jsr-184)

### D82. The interpreter can run on Jazelle DBX, off until a phone has run it

The interpreter is built so that `BXJ` runs bytecode in hardware when JMCR.JE is set and is a plain
branch otherwise: one image serves both cases and the emulator. Frames stay the interpreter's, so
the GC, exceptions and the compiler are unchanged. No interrupt is masked while it runs; the VM's
tick clears JE to get its thread back. `/data/fw89var/java/jazelle` turns it on, `nojazelle` off
whatever else. The default changes only after the owner's results on a phone. The c4 words of the
stock's configuration aren't written: their meaning is unknown and the probe ran without them.
[java.md](java.md#jazelle)

### D88. Java shows one screen-sized ARGB8888 frame

The VM writes its changed pixels into one buffer in javad. The DIF converts it while sending when
nothing covers it; otherwise LVGL composites the same memory as opaque XRGB8888. Only the UI thread
sends, and its hold keeps the VM from overwriting pixels meanwhile. A second buffer would cost 300
KiB on the EL71 and spare the VM only short waits. Only changed rows are sent. The frame is freed
once the VM has ended and its last viewer has closed. [java-display.md](java-display.md)

### D165. The list of Java programs is kept on the phone, and the folders decide

Apps shows Java programs in its first frame. The image keeps their list in the cache folder, one file for
the phone and one for the card last used, tied to that card's own ID.

- **No folder says when its contents changed,** neither on FAT nor on sieffs. So every `.jar` and `.jad` is
  compared by path, size and time, at start, when a card comes in, when Apps comes to the front and after
  every change FW89 makes itself. Only a program that differs is read again.
- **A time that may be wrong doesn't count:** with the clock not set, or within the seconds the file
  system rounds to, the program is read again.
- A damaged file or another card's is never shown.

Details: [java.md](java.md).

### D172. A MIDlet may use the user's files, but nothing of FW89's

It gets both drives without a question, as on the stock with its files allowed. Closed to it are FW89's
own folder on either, other MIDlets' data and everything outside the drives. The natives check this,
below every Java class. See [java.md](java.md).

### D207. Java programs' icons are kept decoded in one file under cache/

Decoding a list's icons takes long enough that the user sees the cup change into each program's own
icon. The time to the first frame is no reason: with the file it is a few milliseconds longer. One
file, read once, instead of one for each program: small files cost a block each and slow the listing.
It lies in the cache folder because it can always be made again. [java.md](java.md)

## Radio and SIM

### D30. Telephony: Osmocom's upper stack on our own MIT layer 1

GSM is OsmocomBB's `layer23` and GPRS is `libosmo-gprs`, on libosmocore; layer 1 is our own MIT code,
written from hardware facts and running from ordinary interrupts as the stock's does. Both live in
SieGSM (D90). Telephony is in every image (D66), so the firmware as a whole is AGPL-3.0. GPL-2.0-only
code is never linked; phoneME is the one exception (D61). The licence inventory is in
[gsm.md](gsm.md#sources-and-licences).

Radio tests on real phones are the owner's, after the emulator tests pass. The IMEI is never changed.

### D33. How the Osmocom stack is built and run

- The sources are fetched at pinned commits (`tools/telephony/fetch_osmocom.py`) and never committed;
  local patches are files applied to copies at build time, as in D28.
- layer23 keeps its L1CTL protocol, over an in-process transport. Layer 1 must send
  `L1CTL_GPRS_UL_BLOCK_CNF` for every uplink GPRS block.
- All Osmocom code runs in one thread, because thread-local storage is compiled away. Its `exit()` ends
  that thread and stops layer 1; the phone goes on.

See [gsm.md](gsm.md#the-app-its-configuration-and-threads).

### D36. GSM test networks, and what FW89 announces

Tests use the emulator's built-in cell, and a native Osmocom network (`tools/gsmnet`) for what the cell
can't do: authentication, ciphering, paging, calls, SMS. Only one Osmocom network runs per machine
(fixed ports). Nothing from the emulator's `bts/` directory is copied, because it has no licence file:
`gsmnet.py` renders its templates and runs its tools from the emulator checkout. See
[gsm-test-network.md](gsm-test-network.md).

FW89 announces GPRS multislot class 1 without EGPRS or GEA, and A5/1 only: layer 1 uses one timeslot,
3GPP TS 43.020 forbids A5/2, and layer 1's A5/3 key layout is unverified.

### D62. The built-in cell's GPRS quirks are handled in the stack

Pages must load over GPRS on the web emulator, so quirks of its built-in cell are handled in the stack
where that is harmless on a live network, and each is written down:

- N201-U is capped at 240, for an emulator limit since fixed upstream; a live network only sees more
  segments.
- On a combined cell access bursts go out only at T3 4–5, 14–36 and 45–46, which is also the standard's
  rule.
- After a packet channel's release the cell's system information is replayed to the packet FSM, which
  otherwise refuses an assignment on the AGCH.

See [gsm.md](gsm.md#packet-service).

### D63. The traffic channel is the stock's: one TCH_26 command, the frame moved onto the timeslot

The DSP carries a TCH/F from one TCH_26 command with the stock's parameters, and the TPU frame is moved
onto the channel's timeslot, so receive, transmit and monitor keep their timeslot-0 positions
([hw/gsm-l1-dsp.md](hw/gsm-l1-dsp.md) fact 34, [hw/gsm-l1.md](hw/gsm-l1.md) fact 23). Shifting the
windows instead would be behaviour nobody has traced. Speech stays in the DSP (D91). See
[gsm.md](gsm.md#calls-and-ciphering).

### D64. One app for GSM and GPRS: `mobile` with the `modem` app's GPRS stack in it

OsmocomBB's `mobile` app runs with the packet stack of its `modem` app in the same process, on one layer
1 and one cell selection. Two processes would both own and reset layer 1, and the modem app has no cell
search of its own. Upstream's code stays as it is; SieGSM's
`third_party/osmocom/port/inproc/l23_gprs.c` and one patch join the two.
The circuit-switched side owns the cell and wins the channel. The VTY command tables are freed after the
configuration is read, so there is no live VTY. See
[gsm.md](gsm.md#the-app-its-configuration-and-threads).

### D90. SieGSM owns the GSM and SIM protocol code and their tests

Layer 1, the SIM protocol, the L1CTL bridge, the Osmocom port and their tests are in the SieGSM
repository, pinned as `third_party/siegsm`. FW89 supplies the NuttX build, board descriptions, drivers,
shared DSP and power services, calibration storage, configuration, transmit policy and IPC. The same
sources run in the HAL harness, on Linux and in the firmware. The interface between the two is D119's.

### D112. The GSM/GPRS stack survives a full heap through a reserve allocator, not per-site patches

Osmocom asserts on, or doesn't check, about 500 allocation sites; patching each is not maintainable. So
every allocation of the stack goes through `osmo_mem.c`: the heap first, then, up to 5 KiB, a 48 KiB
reserve taken when telephony starts. Larger requests fail at once and their callers are patched to fail
cleanly. While memory is short the stack sheds load and logs each episode once. See
[gsm.md](gsm.md#when-memory-runs-out).

### D119. SieGSM is a portable stack with a link-time port

Other firmwares must be able to use SieGSM, so it includes nothing of FW89 or NuttX. The firmware supplies
the functions of `siegsm/port/` at link time and a `struct siegsm_config` of callbacks. FW89's side is
the drivers in `hal/`, the port in `platform/gsm/siegsm_*.c` and the NuttX glue in `os/nuttx/siegsm/`,
because only `os/` may include NuttX headers. `tools/check_independent.sh` in SieGSM checks the
independence. The API is described in `third_party/siegsm/doc/api.md`, FW89's side in
[gsm.md](gsm.md#fw89s-side-of-siegsm).

### D130. The RF transceiver is chosen from the phone's calibration, not its model

The chip can't be read (the RF SSC is write-only) and the stock hard-codes it per build. At every radio
start FW89 takes the Bright 6PLA when the calibration holds that chip's AFC sub-range blocks, EELITE 307
and EEFULL 5436, valid as the E71's stock needs them; otherwise the HD155153NP (HD155165BP on the S68).
The calibration is written at the factory for the chip fitted. On 152 dumps the result matched the chip
each stock build drives ([hw/gsm-l1-rf-bright6pla.md](hw/gsm-l1-rf-bright6pla.md) facts 1–4, 15, 23).

The AFC sub-range follows the stock (facts 25–28) and a move is saved as the stock saves it. That is an
**exception to "EEFULL is never written": only the field at +0x12 of block 5436**. The HAL refuses every
other byte of BCORE, EELITE and EEFULL, whatever the caller asks. D137 covers the only other field. D132
specifies the write protocol. The kits never write EEFULL, so a reflash keeps the value; build images
from the phone's own current fullflash.

### D137. The AFC loop and the downlink timing are the stock's

FW89 runs the stock's frequency loop, with its gains and schedule, in the search, the idle camp, the
access, and the dedicated, traffic and packet channels ([hw/gsm-l1-rf.md](hw/gsm-l1-rf.md) facts 36–55).
The idle camp and the channels also track downlink timing ([hw/gsm-l1.md](hw/gsm-l1.md) facts 26–27), and
neighbours are measured in the stock's rounds (fact 30).

- **The start value's learning writes EEFULL 5439 +0x34, 16 bytes** (the sample count and four sums), the
  second exception to "EEFULL is never written". The block must be version 1 of 0x5C bytes with every
  other byte as loaded; on any mismatch nothing is written and the failure is logged.
- The emulator models no AFC ([emu-gaps](emu-gaps/2026-12-06-afc-no-effect.md)), so only a phone can
  confirm the loop. Its log lines are in every build for that reason.

### D159. The accepted PIN is given to the SIM again after a reset

When the SIM has to be reset while the phone runs, the driver sends it the
PIN the user typed before, without asking. Only to the same card (its ICCID), and only while all three tries
are left. In every other case the user is asked, and no PIN is ever sent that the user didn't type.

### D161. What the SIM can't tell doesn't block calls; what it told does

As in the stock, a SIM that can't say whether fixed dialling is on counts as one with it off. Once it has
said so, only numbers that begin with an entry of its list can be reached, by call, message or code, and
nothing at all until the list is read.

- **FW89's own:** files that couldn't be read are read again a few times. The stock doesn't try again.
- `**05*` (unblocking) is refused unless the PIN is blocked: each wrong use costs one of ten tries.

Details: [gsm.md](gsm.md).

### D162. Where SMS, USSD and Toolkit leave room, FW89 chooses

- A message that failed for a passing reason is sent up to twice more, marked as a repeat, so that the
  receiver's network can drop a second copy.
- The IMEISV's last two digits are FW89's release, not a Siemens version.
- A new mailbox notice is shown only for news. One tape icon stands for all of the SIM's mailboxes.
- The SIM's provider isn't shown below the network's name when both are spelled the same.
- The SIM's poll interval is followed up to 255 s.

Details: [gsm.md](gsm.md).

### D163. The receiver is off between paging blocks only where the stock does it

The EL71 and the S75 switch the receiver's supply (PM_RF2_EN) off between their paging blocks and between
searches. The E71 and the S68 keep it on, and the S66 wasn't seen switching it, so FW89 keeps it on there
([hw/gsm-l1-rf.md](hw/gsm-l1-rf.md) fact 56). The saved current isn't measured, and a phone has yet to show
that no page is missed.

Details: [sleep.md](sleep.md).

### D174. Packet data follows the stock, with four differences

- MM waits 30 s for the combined packet registration, not for all five attempts: a packet channel that
  doesn't work mustn't cost the calls.
- Cause 8 ends packet service after any routing area update, as TS 24.008 asks; the stock counts a failure.
- After two packet accesses without an answer and no other cell found, the 13 s pause follows again; the
  stock sets no timer there.
- The PTCCH counts only on the channel's own timeslot, as FW89 uses one.

See [gsm.md](gsm.md).

### D175. A call is taken up again as in the stock, but END ends every call

- END while the phone looks for a cell ends a held call too. The stock keeps it and sends the DISCONNECT later.
- The carriers are ordered by one new power measurement, not by the averages of the last 5 s.
- The loss sounds at the profile's level. The stock's second tone, for the call's return, is left out: the
  speech path is open again by then.
- A cell that doesn't allow the re-establishment isn't tried (TS 45.008). No such check was found in the stock.

See [gsm.md](gsm.md#a-lost-radio-link).

### D176. The call lists are FW89's own files

`/data` keeps one file for each list (dialled, received, missed), written once when a call ends. The stock's
own lists are neither read nor changed.

### D177. No table of access points

The access point is `internet` until the user enters another one. FW89 doesn't have the stock's table of access
points by network: such a table ages, and a wrong entry is harder to notice than a missing one.

### D178. Automatic answer is for wired headsets

As in the stock, a call is answered after 11 s with a wired headset plugged in, and only when the setting is on
(it is off by default). A Bluetooth headset has its own button for that.

### D194. A number keeps its pauses, and its tones follow the answer

A pause is `p`, or `w` where the source had a wait; both are 3 s, the stock's pause. The tones go out once the
called party has answered, and everything but the call goes by the number alone. The stock writes a pause as
`+`, which other phones don't read, and its vCard import runs the tones into the number.
[ui/README.md](ui/README.md#pauses-and-tones)

### D195. A long message that stays incomplete is told after a minute

A whole one has one notice, as on the stock, which never tells of an incomplete one. FW89 does, once, 60 s after
the last part that came: the parts follow each other within some 10 s, and what the network sends again takes
minutes. [gsm.md](gsm.md#messages)

### D197. END frees the phone before the network has released the call

A call is over for the user with the DISCONNECT, as in the stock, and the next number goes out on the same
channel. Waiting for the network's RELEASE took up to 90 s with one that doesn't answer, and kept an
emergency number waiting too. What still comes for the old call is told apart by its reference.
[gsm.md](gsm.md#calls-and-ciphering)

### D198. The networks' channels are written only when GSM or the phone goes off

They shorten the next start's search, but change with almost every cell. So they stay in RAM until the radio is
off, and are written only if they differ from the file: once or twice a day at most, and never on the radio's
thread. A pulled battery costs one longer search. Four networks are kept, the stock keeps one.
[gsm.md](gsm.md#registering-and-choosing-a-network)

### D199. The SIM's REFRESH reads the whole card again, without a reset

For kinds 0 to 3 the phone leaves the network, reads all files and registers. Reading only the files that
the card names would need a second way through every file, for an event that comes a few times in a
card's life. A reset (kind 4) is refused: it needs the PIN again, and no PIN try may be used that the user
didn't type. [gsm.md](gsm.md#sim-toolkit)

### D200. Only a full mailbox is "memory capacity exceeded"

That cause makes the network hold back every message until the phone reports room, which only a delete
does. Any other failure is a passing one (111): the network sends the message again, and the user is told
once, not at each repeat. A message is refused for its form only if it is cut off inside a mandatory element.
[sms-dat.md](sms-dat.md)

### D209. Without a cell the phone searches every 30 s, however long there is none

The stock uses 30 s without a cell and 20 s with cells in reach but no network to register on.
The stock doesn't lengthen the pause with time either, so a phone that comes back
into coverage finds it within a pause and a search. Its 10 s belong to a "fast search" setting of the
user's, which is off as delivered and which FW89 doesn't have: it would cost a third of the sleep to find a
cell 20 s sooner. [hw/gsm-layer3.md](hw/gsm-layer3.md), [sleep.md](sleep.md#without-a-cell)

## Connections and networking

### D57. The web browser is Agave, a package; the network stack is its own Kconfig fragment

- The browser is Agave, from its own repository (`third_party/fw89-agave`), installed with the default
  packages of the SGOLD2 phones and uninstalled like any other. FW89 has no browser of its own beside it.
- Its engine has code under the LGPL, so it is never linked into an image: anyone can build and
  install a changed package. The separate Agave notices include the source location.
- The owner accepts shipping its polygon clipper, which derives from GPC 2.31 (free for non-commercial
  use only; `tools/licenses/agave/NOTICE`).
- FW89's build makes it, so that the package always fits the image's SDK; one build serves both SGOLD2
  images. The host tests and lint need neither it nor a network.
- The [app store](market.md) uses its own HTTPS client in `apps/market`. Its settings hold an
  optional base URL. Each log upload requires confirmation showing the destination.
  The Store can stream packages directly to flash or download them to disk before
  installation. See [system updates](system-updates.md) for the checks and restart sequence.
- The network options are in `common/net.defconfig`, included by FW89's images and not by `nsh` or
  `bare`.
- [Internet over ADB](adb.md#share-the-pcs-internet-connection) carries Ethernet frames over one
  raw shell stream. The phone uses its normal network stack and the PC runs libslirp as the
  current user. This keeps the PC's interfaces and forwarding settings unchanged. ADB and
  Bluetooth share the code that temporarily takes over the default route and DNS.
- An app can have a debug console command (`command` in `struct fw89_app_def`) for its tests.

See [browser.md](browser.md).

### D59. HTTPS: Mbed TLS in the SDK, Mozilla's roots compiled in, no "continue anyway"

- TLS is the SDK's (`fw89_tls_*`), because apps may include nothing else and any app that opens a
  socket may need it. It is Mbed TLS's 3.6 LTS line with FW89's own configuration, not NuttX-Apps'
  build of it, which brings the whole configuration and its sockets.
- Every certificate is verified; a failure ends the fetch with its reason. A clock that isn't set is
  refused rather than trusted.
- The root certificates are compiled in, not a file: verification must not depend on a store that an
  app can write.
- Without a random source the handshake fails; there are never fixed keys.
- The test certificate authority and its private key in `test/fixtures/tls` are test material, trusted
  only by an image whose test server runs.

See [browser.md](browser.md#https-the-sdks-tls-client-sdksrctlsc-fw89tlsh).

### D71. PC file access is the Siemens OBEX service on the data cable

FW89 speaks what the stock phones speak: AT commands, `AT^SQWE=3` into the FlexMem OBEX service,
`+++` back. The stock's PC tools work unchanged, and it deviates only where the stock mishandles its
input. The debug console, the log and the PC share the one port: obexd reads every byte, and the log
is muted during a session. Files go through the file system only. [obex.md](obex.md)

### D94. Bluetooth is off by default and one worker owns the controller

Bluetooth starts off on a new phone; afterwards the user's last choice is restored. One worker owns the
BRF6150 on USART1, which leaves USART0 to the console. The EL71 and E71 use the same driver without a
board-specific step ([hw/board-e71.md](hw/board-e71.md#bluetooth)). Each start writes one result line to
the normal log. The console provides `fw89 bt`. Session rules:
D142. See [bluetooth.md](bluetooth.md).

### D128. The cable's port changes speed as on the stock, and always finds its way back to 115200

`AT+IPR` has the stock's answers and timing. The port returns to 115200 on `+++`, on `AT^SQWE=0`
from mode 2, on a cable change and at a restart, and also when input makes no sense for 3 s, which
the stock doesn't do. That way the debug console is never stranded. The speed is not stored.
[obex.md](obex.md#speed)

### D129. The port offers speeds above 921600, the same list on both families

The stock's NewSGold list, then 1228800, 1500000, 1625000, 2000000, 3000000 and 3250000: the rates
USB serial adapters make. The stock has no mechanism above 921600 to copy. [obex.md](obex.md#speed)

### D142. One selected Bluetooth peer and service per session

The worker owns a single ACL link and requires encryption before any profile data. When the peer switches
encryption off, nothing is sent until it is back, for 3 s at most (D201). The rules behind the
behaviour in [bluetooth.md](bluetooth.md):

- A bond identifies a peer; it doesn't select a service. The chosen mode, access level and automatic
  connection are stored per device, apart from the keys. An authenticated peer's saved mode is accepted
  without asking. 64 bonds are kept, and removal is always explicit.
- Digits are asked for only on the controller's PIN request, so a computer can supply the PIN first. The
  controller uses legacy PIN pairing.
- Disconnecting, from either side, pauses automatic connection to that device until the next Bluetooth
  start; a radio timeout does not.
- The Files share covers Data/fw89var with the same access level as Data.
- Automatic codec choice prefers SBC unless an AAC-LC source can pass through unchanged, because the ARM
  can't encode AAC next to the music decoder.
- A UART rate chosen for a test lasts one Bluetooth session. The normal start uses 1625000 baud, then
  921600 and 115200.
- SSH is opt-in per network session ([pan-ssh.md](pan-ssh.md)).

### D145. USB shows every disk of the phone

On every phone, with an installed image, a USB cable offers `/data`, `/cache`, `/config` and the card as
removable disks.
FW89 gives them up only after the PC has configured the device, and takes each back on eject or
unplugging.

- The card is handed over as raw sectors. The internal volumes are a FAT16 view of the phone's
  files; the PC never writes the internal flash directly.
- The phone goes on using its internal files while the PC works on a snapshot of them. The PC's view
  isn't updated: a FAT host has no way to learn of changes, and would write its old tables over them.
  The phone's writes aren't held back in RAM either, where a power cut loses them and photos don't fit.
- A file changed on both sides is kept twice. For the phone's own settings and messages the phone's
  version wins.
- A disk that can't be claimed is shown read-only, with the reason in the log.
- A write that a volume refuses costs the files it belongs to, not the session.
- An eject is answered at once and the phone saves afterwards, because a PC gives up on a command after
  30 to 60 s and saving can take longer. What such a save loses is shown on the phone.
- The USB worker polls ADB and mass storage on separate bulk pairs. Both start enabled.
  The phone can turn either off independently, and both switches keep their settings across
  restarts. Ejecting all disks on the PC pauses sharing until the next attachment or until the
  user turns it on again.
- The connector follows each stock's order. A powered serial adapter keeps the port. During a session
  nothing looks for a headset or another accessory on its lines.

[usb.md](usb.md), [hw/usb.md](hw/usb.md)

### D181. A PC sees the write protection of /data's files, and one it writes to anyway is kept

- The mark is FAT's read-only one. A PC can ignore it, so the phone keeps both files as when both sides
  changed one: the PC's has the name, the phone's becomes `name (phone).ext`, both are protected.
- Taking the mark off or putting it on at the PC does so on the phone. A mark that is missing from a file
  made anew says nothing, as few programs carry it over.
- Deleting a protected file on the PC deletes it: Windows and `rm` ask first.
- What the PC wrote itself since it connected isn't kept a second time.

[usb.md](usb.md#the-phone-writes-too)

### D190. A Bluetooth write waits for its DMA transfer

The writer sleeps until the last byte has gone. Returning at once would let the encoder go on meanwhile, but
other threads use that time already, and it needs a second buffer and errors that arrive later.
[hw/bluetooth.md](hw/bluetooth.md)

### D201. A Bluetooth link waits 3 s for its encryption, and sends nothing meanwhile

Controllers switch encryption off for a role switch, which a headset may ask for at any time since the
link policy allows it as the stock does. Ending the link at once would lose such a headset. The stock waits
3 s and goes on sending in clear. FW89 waits as long but holds back everything, because music, files and
network traffic must never be on the air unencrypted (D142). [hw/bluetooth.md](hw/bluetooth.md#links)

### D202. The remote control has two service records, AVRCP 1.4 over AVCTP 1.3

FW89 needs 1.4 to set the headset's absolute volume, and the specification pairs it with AVCTP 1.3. Target
and controller are separate roles with a record each, as in the stock, whose records say 1.0.
[bluetooth.md](bluetooth.md)

### D205. A headset that ran dry waits for 200 ms of sound and goes on where it stopped

Sending each block as soon as it is decoded gives a row of short gaps while the CPU is nearly full. One gap
that is up to 0.5 s longer disturbs less. Silence sent in between, or decoded sound left out to catch up,
would only make sense if something ran in step with it, as a video does, and that path is not held back.
What already lies in Bluetooth's queue is still lost when the link stands still ([bluetooth.md](bluetooth.md)).

For the same reason the decoder's overload rule may not use up sound that is there: the UI is slow for a
moment instead. [audiod.md](audiod.md#buffering)

### D216. The phone as a Bluetooth speaker: its own volume wins on connecting, and Music is the sender's player

When a sender connects, the phone keeps its level and tells it to the sender, which would otherwise push
the one it remembers; after that either side sets both.

While a phone uses FW89 as its speaker, Music is that phone's player. It shows the sender's song and
device name, and the media keys go to the sender from the moment it connects. A song of the phone's own
that plays pauses the sender and takes the keys and the screen until the sender plays again. "This
phone's music" in the options opens the library. SGOLD phones decode to mono at half the rate and offer
a bitpool of at most 35: their UART can't carry Android's usual 53 without gaps.

### D219. The SSH server is a package

Dropbear and its ciphers ship in
the `ssh` package: preinstalled on the SGOLD2 phones, a file beside the install files on SGOLD, whose core has
the least room. Dropbear uses its own ChaCha20-Poly1305 and HMAC instead of NuttX's `/dev/crypto`, which a
package can't carry, and compares the password in RAM instead of through a password file. A store job stops the
server, as it stops music. Images keep NSH for the console (D100). [pan-ssh.md](pan-ssh.md#the-package)

### D223. SDK 1.0 starts a new module ABI

The store and the standalone loader check the module SDK major before resolving names
or comparing structure versions. A reused symbol can now have a different argument order,
and the structure counters restart at one. Rebuild all packages together. Keep the
firmware import list separate from the public SDK. See the [migration index](../sdk/migration-1.0.md).

The shell owns the home role. A UI package may declare eligibility, but the user selects
an installed launcher after installation or in Settings. The shell retains the built-in home, reserved keys
and lock screen. It records a pending launch before starting the replacement so that
an interrupted start can fall back without repeating the same launch on every boot.

### D225. Each app has a folder of its own, which FW89 finds from the caller

An app's files are in `/data/fw89var/apps/<ID>/`, with any subfolders. Settings, saves, notes and other small
files always stay there, so they are at hand with the card in or out (`fw89_app_get_path`). Large
ones, such as Telegram's cache, the files of Java games and Viewer's undo copies, go to
`/card/fw89var/apps/<ID>/` while a card is mounted (`fw89_app_get_large_path`). The app chooses, since
FW89 can't know a file's size before it is written. A large file or folder that is in the phone already
stays there, and nothing large is copied between the drives. SDK 1.1 put small files on the card as well:
each moves to the phone, if it has at most 64 KB, when its app asks for it. `fw89_app_get_path` takes no
ID: the return address says which module calls, so it works on every thread and an app can't name
another's folder by mistake. It is no protection, since packages run with full rights. A console
program is known by its task, a library stands for its package, and an app linked into the image has
its ID from the build. The lookup doesn't take the store's lock, which a job can hold for long. SDK
1.0's `fw89_app_get_file_path` stays for old packages and FW89's own data: always the phone's folder. A file under the
old name `<ID>.<name>` moves when its app first asks for a path, so nothing has to run at an update. For a
package built with SDK 1.0 it stays where it is while the app has no folder, since such a package may list
its files by those names, as Notes did. Older firmware doesn't find the files that have moved. Files and the idle screen look for their files
without making the folder.

### D227. A module without room for a second copy is relinked where it lies, with files on the disk

A firmware update can move a function that installed packages call, and their records must then be
linked again. The safe way, a second copy, needs as much free space as the module has, which a full area
of 8 MB never has for a browser of 2 MB. Saving the whole module on the disk needs the same space there.
So only the erase blocks that change are written, and each lies on the disk while it is erased, with the
list of all changed words beside it. That takes little more than one block, wears the flash least and, unlike an update
in place, leaves nothing uninstalled after a power cut. A copy stays the first choice, since it needs no
disk. See [apps-store.md](apps-store.md#relinking-without-room-for-a-copy).

### D224. App visibility controls display timers

The UI thread owns screens, input and app callbacks. Bounded SDK jobs run one priority
below it on the phone and wake it on completion. A private worker can signal an app-owned
listener by ID. Closing the app invalidates the ID. The worker must still protect its
data and finish before its code can unload.

Display-only periodic work opts into foreground timers. They restart with a fresh period
when the app returns. Regular timers, recording, protocol processing and user-initiated
jobs can continue in the background. This keeps existing packages compatible and avoids
suspending threads that may hold locks. Java suites default to running when minimized.
The user can instead pause a suite immediately or after five seconds. The VM parks between
time slices and wakes on return or exit.

### D228. Install directly writes over the old app while it downloads

A single app from the Store goes to flash block by block as it arrives, over its old version. This needs no
memory or disk space for the package and ends with the download. The price is that a break leaves the app
unusable until it is installed again, which the Store says. *Download, then install* keeps the old version
until the whole package is there. Firmware can't be written while it arrives: it replaces the code that
downloads it. See [market.md](market.md) and [apps-store.md](apps-store.md#over-the-old-version).
