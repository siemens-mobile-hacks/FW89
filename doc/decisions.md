# Decisions

Each entry says what was decided, why, and what follows from it. New decisions are added at the
end with the next number; a decision that replaces an earlier one says so, and the old entry gets
a "Replaced by" line. An entry that no longer holds keeps its number with one "Removed" line
naming its successor, so references don't dangle and numbers are never reused. All entries below were made by the owner on 2026-12-06, after the research
in [research/](research/).

## D1. Own code, blobs only where unavoidable

FW89 writes its own kernel glue, drivers, services, UI and apps. Binary parts of the stock
firmware are used only where a rewrite is unrealistic. They are extracted from the user's own
fullflash at build time and never committed.

*Why:* the goal is firmware that is easy to maintain, which rules out running the stock core
underneath. The stock code is one monolithic RVCT image on Nucleus PLUS, and its UI reaches the
GSM stack through undocumented messages plus direct calls (research/stock-firmware.md).

## D2. Targets

- Version 1: EL71 and S75.
- Later: the other SGOLD2 phones (S68, SL75, E71, M81, C81, CL61, …) and the SGOLD x65/x75 phones
  (PMB8875, 8 MiB RAM).
- E-GOLD (x55) is out of scope.

*Why:* every SGOLD and SGOLD2 phone has the same ARM926EJ-S core, and the emulator models most of
them. The E-GOLD phones use a 16-bit Infineon C166 core with segmented memory, are built with the
proprietary TASKING C166 compiler, have much less memory and are not emulated. The owner allowed
dropping them if they complicate things, and they do.

*Second v1 phone:* the owner first picked the S68, then changed it to the **S75** because it is a
more popular model. The S75 also tests the board layer harder:
- it is a different platform family (x75 instead of ELKA);
- it has two Intel flash chips with 128 KiB blocks instead of one ST chip with 256 KiB blocks;
- it has a different LCD (SSD1286), at 132x176;
- its flash layout is different.

The S68's no-card-slot case moves to a later phone.

*2026-12-10:* work on the S68 as the third board has started (D69).

## D3. Emulator first, the bootcore stays

- FW89 is developed and accepted on pmb887x-emu. Real phones come later and rarely.
- The stock bootcore is never rewritten. FW89 replaces the stock firmware in the firmware slot
  at flash offset 0x80000. There is no dual boot.

*Why:* using hardware is slow, and the owner does not want to risk a phone. The bootcore is the
recovery path (service-mode flashing works without a firmware) and rewriting it is the one truly
dangerous operation. The EL71 bootcore only checks the word `CJKT` at 0xA008003C before jumping
through 0xA0080038, so no bootcore change is needed.

## D4. NuttX as the kernel, kept replaceable

FW89 runs on Apache NuttX. Only the `os/` layer may include NuttX headers. Register drivers in
`hal/` are OS-agnostic and get OS services through a small `hal/os.h` contract. Services, UI and
apps use POSIX and FW89's own APIs.

*Why:* NuttX already has a VFS, littlefs and FAT, an MTD layer, pthreads and message queues, a
serial shell, a TCP/IP stack for GPRS later, ELF loading and ARM926 support. That leaves FW89 to
maintain only its chip, board and application code. The owner wants to be able to swap NuttX out
if it gets in the way, so nothing above `os/` may depend on it.

*Rejected:*
- Linux: 8–16 MiB of RAM, and a GSM layer 1 needs hard real time.
- FreeRTOS: FW89 would have to write or vendor all the middleware itself.
- An own kernel: everything would be reinvented.
- Eclipse ThreadX: not POSIX, smaller community.

## D5. C everywhere

All firmware code is C17. Host tools are Python or TypeScript, whichever fits.

*Why:* NuttX, LVGL and every codec candidate are C. One language means no FFI, one style and the
easiest path if NuttX is ever replaced.

*Rejected:*
- Rust: its ARMv5TE bare-metal target is tier 3, with no ARMv5 compare-and-swap atomics and no
  NuttX target for ARMv5.
- C++: a second style and a libcxx setup, for little gain over C.

TypeScript is used where an existing `@sie-js` library already does the work (fullflash
partitions, FFS).

## D6. License: MIT, permissive dependencies first

- FW89's own code is MIT.
- Dependencies are permissive first (Apache-2.0, MIT, BSD, zlib, CC0; OFL for fonts).
- GPLv2-or-later code is used only when nothing else exists. It makes the combined binary GPLv3.
- GPLv2-only code is never linked with NuttX.

*Why:* the owner wants "the freest possible" license: MIT where possible, then GPLv2, and GPLv3
only if all else fails. NuttX is Apache-2.0, which is compatible with GPLv3 but not with GPLv2,
so GPLv2-only code (for example phoneME, see D16) cannot share a binary with it.

## D7. The bsp as a submodule, for data and the header generator

The pmb887x bsp (MIT) becomes a git submodule. FW89 uses its board TOMLs, register and peripheral
`.cfg` files and its generated headers, so register definitions are the same ones the emulator
is built from. FW89 writes its own drivers and uses the bsp's hardware-validated unit tests
(`bsp/unit/*`) as reference.

*Why:* the bsp's real value is its data and its validated tests. Its drivers are thin (~3.5k
lines). The bsp's README forbids AI-written contributions, so FW89 sends nothing upstream; the
owner forwards anything worth sending.

## D8. Flash layout: FW89's own map; /data and the card

- **FW89 owns the flash layout (owner, 2026-12-06).** The stock partition table, TEGIC and the
  language and resource areas don't define FW89's regions.
  - All flash is FW89's except the bootcore (BCORE) and the EEPROM regions (EELITE, EEFULL).
    EXIT is FW89's too (owner, same day).
  - Each board overlay defines FW89's map; it is not read from the stock firmware.
- `/data` is sieffs, the phones' own file system (D67, D68): the stock FFS volumes inside the
  data region are mounted where the stock keeps them (D38, D93), not reformatted.
- The memory card uses FAT with long file names (D25, D32).
- Paths are POSIX only (`/data`, `/card`); drive letters were dropped with D17.

*What the regions hold:* checked in EL71v45 and S75v40lg1 (non-0xFF share per region):

| Region | EL71 | S75 | What it holds |
|---|---|---|---|
| EELITE | 23 % | 35 % | phone-specific EEPROM blocks: calibration, settings |
| EEFULL | 23 % | 27 % | phone-specific EEPROM blocks: calibration, identity |
| EXIT | 28 % | 22 % | the stock's crash and turn-off log, format in [hw/exit-crashlog.md](hw/exit-crashlog.md) (the model string is in its firmware-info records); FW89's anyway |
| unnamed region | empty | empty | – |
| S75 UNUSED region | – | empty | – |

The EEPROM data can't be recreated if lost. FW89 reads calibration from EELITE and EEFULL but
never writes them. EXIT and the empty regions are FW89's.

## D9. UI: own design, mockups first, broad Unicode

- The look is FW89's own, with free fonts and icons committed to the repo.
- An interactive mockup page at 240x320 and 132x176 is approved by the owner before any UI code
  is written.
- Text is UTF-8 inside FW89. Fonts cover a broad part of Unicode, with rarely used scripts and
  ranges stripped to save flash.

*Why:* the owner wants an own design rather than the Siemens look, and wants to approve it
before effort goes into it.

## D10. Version 1 scope

- **Media player:**
  - Formats: MP3, AAC/M4A, WAV, AMR, FLAC, OGG Vorbis.
  - Tags (ID3, MP4, Vorbis comments) and embedded cover art.
  - Background playback controlled from the idle screen, the side keys and the headset button.
  - Equalizer presets.
- **Phone shell:**
  - Idle screen with clock, battery and status icons; main menu, softkeys and keypad lock.
  - File manager: copy, move, delete, rename. Rename uses multi-tap input; T9 is proprietary.
  - Settings: volume, brightness, backlight timeout, date and time, language, about.
  - Power: on and off with the END key, battery gauge, charging screen, low-battery shutdown,
    sleep.
- **Not in v1:** GSM.

*Why:* the owner chose the media player as the first usable feature. It exercises display, input,
storage, audio and power without needing a radio stack.

## D11. Audio: DSP first, ARM decoding as the fallback, built in parallel

- The player prefers a DSP decoder for every format where one exists.
- Research spikes settle the DSP toolchain and the DSP memory budget first. FW89 then writes its
  own DSP decoders per format, FLAC first.
- ARM decoders are developed at the same time, on the host, as the guaranteed fallback.

*Why:* the owner wants the CPU used only when the DSP options are exhausted. The Motorola
community decoded FLAC on a phone DSP. Research then showed two limits:
- The DSP mask ROM almost certainly has no MP3/AAC decoder. The bsp's validated EL71 driver uses
  command 41 as a scaling command, not "MP3".
- With the stock startup stream loaded, only about 1.3k of the 8k words of DSP program RAM are
  free.

Building both paths at once keeps v1 from waiting on the riskiest part.

*S75 audio scope (owner, 2026-12-06):* the emulator doesn't fully model the S75's audio yet.
On the S75, version 1 only researches and accepts plain WAV (PCM) playback through the stock
stream. DSP decoders, EQ, volume curves and routing are researched and accepted on the EL71.
ARM-decoded formats reach the S75 through the same PCM path, so they are expected to work there,
but their S75 acceptance waits for the emulator.

## D12. The stock DSP startup stream is used permanently

The DSP is started with the stock startup stream, extracted at build time from the user's
fullflash (mask ROM 0801: EL71 0xA0C83C18, S75 0xA0CBF584; [hw/dsp-boot.md](hw/dsp-boot.md)). FW89's own DSP code is added with WRITE_PROG
after the stream's BRANCH (S0.3: the start code zeroes the free P-RAM, so PLOAD records placed
before the BRANCH are lost; see D23).

*Why:* the stream sets up the command routes that the audio path depends on. The owner chose to
keep it rather than write a replacement.

*Amended by the owner, 2026-12-14: the stream is bundled into every image and never read from
the phone's flash at run time.*
- **Every image carries the stream:** flash images and RAM-boot payloads alike. `tools/fw89.py
  build` takes it from the fullflash the build is given (`FW89_AUDIO_<PHONE>`, else
  `FW89_FULLFLASH_<PHONE>`), checks its SHA-256 against the board's `[dsp] stream_sha256`, and
  builds it into the image (`tools/dsp_bundle.py`, the generated `gen/fw89_dsp_stream.h`, in
  `build/` only, never committed). A shared image carries one per phone it has a fullflash for.
- **At run time** `platform/dsp` boots the DSP from that copy, after the same record walk,
  hash and mask checks as before (a safety check: a damaged image is refused, not booted). The
  RAM boot's search of the stock firmware (`dsp_stream_search()`, [hw/dsp-boot.md](hw/dsp-boot.md)
  fact 23) is gone; the flash image's stock region keeps its stream entry for the install tools,
  but the DSP boot doesn't read it.
- **Build rules:** a fullflash without an accepted stream fails the build with the reason. A
  build with no fullflash for a phone (CI, D18) succeeds and prints a WARNING that the image
  carries no stream; on that phone the DSP then stays off (`dsp: refused: the image carries no
  DSP stream …`), as builds without stock audio resources already do. *Amended by D124: an fw89
  image or RAM payload without a fullflash for each of its phones fails to build; only the bare
  bring-up builds still warn.*
- *Why:* on the owner's EL71 a RAM boot was refused ("no accepted DSP stream in the stock
  firmware at 0xa0080000-0xa0f80000") although his December 10 dump holds the accepted stream
  at 0xA0C83C18 and the DSP had booted on that phone in hardware run 3: the phone's flash had
  most likely changed since. With the stream in the image, the phone's flash contents don't
  matter. The cost is the stream's size in each image (EL71 14,742 bytes, S75 and S68 v52
  14,752).

## D13. Emulator problems are reported, not worked around

When FW89 hits an emulator bug or a missing model, the agent writes it up with a minimal
reproducer in `doc/emu-gaps/` and stops that item. Nobody sends patches or issues to the
emulator or bsp projects except the owner.

*Why:* workarounds distort the firmware for real phones. The same rule was set earlier for
node-sie-serial's emulator tests.

## D14. Reverse engineering: facts only

The stock firmware may be studied in Ghidra (project /es89/EL71) for hardware facts. Each fact is
written up in `doc/hw/` with its addresses, and code is written from the write-ups. Decompiled
code is never transcribed.

*Why:* FW89's code is MIT and must not contain Siemens code.

## D15. Process

- Docs and the full v1 roadmap come first, with one brief per task.
- Work lands directly on `main`. Task agents read the shared [BRIEF.md](../BRIEF.md) and may use
  a temporary worktree, which is removed once its work is merged. There is no fixed limit on how
  many agents run at once.
- es89's `tools/emu.py` (the owner's) may be copied into FW89 under MIT as the base of the
  emulator driver.

*Why:* one branch keeps every agent on the current code; a worktree is only a place to work
without disturbing the others, not a branch that lives on.

## D16. After v1: SDK and loadable apps, then J2ME with phoneME

- The next milestone after v1 is loadable apps with a versioned public API (an SDK). v1 apps
  already compile only against `sdk/include/fw89`.
- J2ME comes after that, using phoneME Feature (CLDC HotSpot + MIDP), ported through its javacall
  layer onto FW89's APIs. It is the same VM family as the stock firmware's "Sun CLDC HotSpot VM".
- phoneME is GPLv2-only, which conflicts with Apache NuttX in one binary (D6). The owner accepts
  that question for now. It must be settled before J2ME ships: for example a separately loaded
  module, or an OS layer compatible with GPLv2, which is one more reason to keep NuttX
  replaceable. **Settled in [D61](#d61-j2me-phonemes-cldc-vm-with-fw89s-own-midp-20-is-in-every-image-which-is-therefore-gpl-20-as-a-whole)
  (2026-12-09): the image with the VM ships as GPL-2.0 as a whole; since 2026-12-10 every
  image has it.**

*Why:* the owner's priorities after the media player.

*Consequence for v1:* the SDK offers a canvas surface LCDUI can draw on, key press/release/repeat
events with game actions, tones (MIDI later), and file and record storage.

## D17. No stock Siemens ELFs (ElfPack, swilib)

*Owner, 2026-12-06:* "Forget stock Siemens elfs." FW89 will not run existing Siemens ELFs, and v1
keeps nothing for it:
- no foreign-SWI hook; the SVC handler is NuttX's own;
- no drive-letter paths (`0:\`, `4:\`); paths are POSIX only;
- the ELF loader (T7.3) is for FW89's own loadable apps built against the SDK (D16).

*Replaces* the earlier "on the radar only" decision of the same number.

## D18. CI: local first, no synthetic boot stub

- `scripts/check.sh` runs lint, both board builds, host tests and emulator tests. It is written
  so GitHub Actions can run it unchanged later.
- Emulator tests run on a copy of the user's fullflash, named by `FW89_FULLFLASH_EL71` and
  `FW89_FULLFLASH_S75`, and are skipped without it. GitHub Actions will therefore only build and
  run host tests.

*Why:* the owner declined an emulator-only replacement bootcore for blob-free CI.

## D19. When unsure, follow the stock firmware; Siemens code only as a temporary fallback

*Owner, 2026-12-06.* For hardware sequences FW89 doesn't fully understand (SDRAM init was the
first case):
1. **Follow the stock sequence exactly:** same registers, values, order and delays, written up as
   facts in `doc/hw/` (D14). Don't "improve" it until the reason for each step is known.
2. **If that isn't possible** (for example, the routine is too large or too opaque to write up),
   FW89 may run the stock routine itself as a temporary measure:
   - like the DSP stream (D1, D12), it is copied from the user's fullflash at build time into
     the `stock` flash region, checked against accepted SHA-256 hashes per firmware version,
     and never committed;
   - only self-contained routines (no calls into the rest of the stock firmware, no stock RAM
     state); otherwise fall back to replaying its recorded register writes;
   - each one is listed in `doc/stock-code.md` with its source address, why it is needed, and
     the roadmap task that replaces it.

*Why:* it gets FW89 running on real hardware sooner without guessing at sequences that can
damage nothing but are hard to debug, and keeps the repository free of Siemens code (D6).

## D20. UI navigation and running apps

*Owner, 2026-12-06, reviewing the first mockups (T0.3):*
- **END:** as amended on 2026-12-11 below (the END menu on the idle screen, END held, XTask).
- **Running apps:** apps keep running when you leave them. A key shows the list of running apps
  and their screens to switch between: the S75's BROWSER (OPERATOR) key at [1,6]. The EL71 has
  the same key at [1,6], labelled DIRECT LINE, with the same stock key code (0x11; T3.3,
  `doc/hw/keypad.md`), so it is the switcher there too. *Amended 2026-12-06 (coordinator):* this
  first said the EL71 had no BROWSER key and used its PTT side key; that came from the bsp's
  shifted EL71 key names. Roles now follow the stock key codes, so each role is the same key on
  both phones: MUSIC is [2,6], and play/pause is the side key that sends the S75's play/pause
  code (the bsp's EL71 "PTT").
- **CJK text:** the owner can't judge its legibility. Keep the CJK fallback at the largest size
  that fits, and treat legibility as unverified.

- **No `C` key:** Siemens phones have none. In text input the right softkey erases the character
  before the cursor (held: erases repeatedly); with the text empty it goes back, as elsewhere.
- **Boot screen:** the Viktor89 snowflake from the SE89 project
  (`/workspace/es89/icons/boot-source.webp`, 512x512 RGBA, the image SE89's switch-on logo
  uses). FW89 copies it into `assets/images/boot/` with a PROVENANCE note (owner-supplied asset)
  and scales it per screen size.

*Consequence:* the app manager runs several apps at once, each with its own screen stack, within
the memory budget (architecture §6 "UI", §8).

*Amended 2026-12-10 (owner): in the switcher the left softkey is "Idle" (to the idle screen, the
apps keep running); `#` closes the focused app (XTask amendment below).*

*Amended 2026-12-11 (owner): "When pressing end button on idle screen, change it to the menu with
options "Switch Off", "Restart", "Turn GSM off/on"", and "holding end should not open it. Holding
END on idle turns off the screen."*
- a short END on the idle screen (unlocked) opens the END menu, an options sheet titled "Phone":
  *Switch off* (the shutdown screen at once: the menu is the question, there is no other),
  *Restart*, and *Turn GSM off* or *Turn GSM on* as GSM is. Back or END closes it;
- END held on the idle screen turns the screen off, as powerd's backlight timeout does
  (`POWERD_REQ_SCREEN_OFF`); any key lights it again (the first one only lights it, as after the
  timeout). The keypad lock is untouched: held on a locked idle screen it also turns the screen
  off and the lock stays; held elsewhere END still only goes to the idle screen (in a call too: it
  doesn't hang up, see the 2026-12-11 amendment below). Nothing switches the phone off from a held END any more;
- GSM off is kept over restarts, like flight mode (services/telephony's settings namespace
  "telephony"), and no call can be made while it is off, emergency calls included;
- *Restart* restarts the phone through the stock's SCU reset (doc/hw/watchdog.md facts 24-26):
  a flashed FW89 starts again. A RAM boot returns to flash, where the stock firmware may
  load FW89 from a card if patched. Since 2026-12-11 (the owner's EL71 didn't come
  back) FW89 first puts the phone the way the stock's own restart leaves it (watchdog.md facts
  27-31: PM_WADOG low with its last edge 450 ms old, caches and MMU off, the flash asynchronous,
  every clock on the oscillator), sends the DSP no command, drains the console and logs
  `power: restart: SCU reset as the stock's (...)` first.
  Since 2026-12-13 EL71 first blocks backlight activation, drains the shared VBOOST through
  any lit backlight and verifies that the PMIC reports LED2 off. Failure selects the normal
  switch-off path to avoid resetting flash LED control pins with an unconfirmed supply
  ([hardware report](hw/watchdog.md#el71-restart-report-2026-12-13)).
  Also on 2026-12-13, EL71 and S68 RAM builds began requesting normal stock mode
  0x12 in SRAM after the MMU is off. With END released, clearing the record let
  the stock choose switch-off. The paired [stock controls](hw/watchdog.md#paired-stock-restart-controls-fact-34)
  show sustained watchdog service with the request. EL71 writes both revision
  slots and S68 writes 0x80000. S75 and flash builds retain their previous reset
  behaviour. Physical restart on the affected phones remains unverified.
The "Switch off? Playback stops and files are saved." dialog and its strings are gone.*

*Amended 2026-12-11 (owner): "Red button should minimize all windows and show Idle screen. When
pressing the task switcher key, the current task should be active. I want to match Xtask". The
coordinator compared XTask, XTask3 and XTask4 (doc/ui/README.md, "XTask"); the owner then
decided, each "like XTask":
- **END short:** the idle screen from any app or screen, every running app left on the screen
  it was on (nothing closed or backed out); the main menu and the dialler (its number dropped)
  close. An open dialog, options sheet or progress is cancelled first (a copy stops), as the
  held END did. In a call, on the idle screen (the END menu) and with the keypad locked END is
  unchanged.
- **END held, outside the idle screen:** back one screen, what the short press did before
  (XTask's held red key is the firmware's own red press). On the idle screen it still turns the
  screen off; in a call it still goes to the idle screen behind the call and does not hang up
  (owner, 2026-12-11: "No" to a held END hanging up; the short END rejects or hangs up).
- **In the switcher:** a short END does nothing, a held one closes the switcher.
- **Cursor and order:** most recent first; the switcher opens on the second card, the one used
  before the one in front (XTask's Alt-Tab). The switcher key pressed again switches to the
  focused card, as Centre, instead of stepping to the next one.
- **Idle card:** the idle screen (with the main menu and the dialler) is a card, "Idle screen",
  in recency order, its thumbnail the idle screen; it can't be closed. With no app running the
  switcher still shows "No apps running". The left softkey *Idle* stays, as XTask and XTask3 have
  both (the owner left that choice open).
- **Close key:** `#` closes the focused app instead of `*` (XTask's key); the hint reads "# to
  stop".
SDK 0.24: an app's key function sees END only when it is held (as an END press: "back").*

## D21. The mockups are approved for version 1

*Owner, 2026-12-06:* the T0.3 mockups (draft 1, https://claude.ai/artifact/SAE2CoPcxzJSTNiCti7ufA)
are approved, with the D20 changes applied in draft 2 (END short/long, running apps and the
switcher, the Viktor89 boot screen, no `C` key). Every other choice in draft 1 stands:
- the list main menu;
- Phosphor icons;
- Noto fonts;
- the softkey rule;
- the keys that work while locked;
- hold `#` to lock;
- the rename rules;
- dark theme by default with a light variant.

*Why:* it is enough for the MVP. The design may be reworked later; UI code should take the theme
from `doc/ui/tokens.json` so that a rework stays cheap.

## D22. DSP audio facts turned into rules (S0.2)

*Coordinator, 2026-12-06, from S0.2's write-ups in `doc/hw/dsp-*.md`; within D11/D12:*
- **Output rates:** FW89 plays PCM through the stock path only at 32, 44.1 or 48 kHz (the three
  I2S clock profiles, PMIC DAC rate codes 6, 7, 8). Other rates are resampled first, until the
  stock path's sub-32 kHz mechanism is understood.
- **FW89's own DSP code** goes at P:1A5E or higher (free on both phones: EL71 from P:1A59, S75
  from P:1A5E, to P:1FBF, about 1.38k words), and its command IDs come from 53–66 (routed to the
  mask ROM's reject handler by both stock streams).
- **AMR-NB** is decoded by the mask ROM (command 25), so it is the DSP backend for `.amr`.
  opencore-amr stays the ARM fallback (and the only AMR-WB decoder).

## D23. FW89 DSP code: load order, toolchain and tests (S0.3)

*Coordinator, 2026-12-06, from `doc/spikes/S0.3-dsp-toolchain.md`; amends D12 and D22:*
- **Load order:** the stock stream's records, FW89's DLOAD (data) records, the BRANCH, then
  WRITE_PROG of FW89's code at P:1A5E or higher, then the routes for IDs 53–66 last.
- **Toolchain:** Teakra's teak-assembler (MIT), from the fork pinned at 48b078bf and built by
  `dsp/tools/build-teakra.sh`; sources go through `dsp/tools/dspasm.py`, and
  `dsp/tools/dspstream.py` turns the records into a generated C header built into the image.
- **Tests:** DSP routines are tested in the emulator through their commands
  (`test/emu/<board>/<name>/run.py`, exit 77 when skipped). Teakra's interpreter isn't
  bit-exact (40-bit accumulators against TeakLite's 36), so it is not a test oracle.
- **FLAC on the DSP: go.** About 570 words of P-RAM and about 5 MHz of the DSP's 138.67 MHz
  (estimate), decoded in bounded chunks into the stock PCM buffer when it asks for a refill.

## D24. ARM decoders: build flags, C++ for the PV decoders, linking (T5.1)

*Coordinator, 2026-12-06, from T5.1's reports and `doc/audiod-decoders.md`:*
- **Flags:** the vendored codecs build as ARM (not Thumb) at `-O2 -fwrapv`, in debug images too.
  -Os would save 51 KB of flash but costs AAC 20 %, AMR-WB 32 % and Vorbis 17-18 % more
  instructions, and CPU time at 104 MHz is scarcer than flash. `-fwrapv` because the codecs rely
  on signed overflow wrapping.
- **C++ only for the PV decoders:** pvmp3 and PV aacdec are C++ sources and are compiled as
  such, with `-fno-exceptions -fno-rtti -fno-threadsafe-statics`; the image links as C and
  contains no C++ runtime. FW89's own code stays C17 (D5); this is an exception for vendored
  code only.
- **PV aacdec keeps PS** (HE-AAC v2), at 136 KB of state per stream, because HE-AAC v2 is common
  in downloaded music.
- **audiod's decoding thread** gets a 16 KB stack (8 KB is the most measured, Tremor's `alloca`).
- **Linking:** audiod registers the decoders (`dec_register_arm()`), so every image links them.
- **Ranks:** `DEC_RANK_DSP` (200) over `DEC_RANK_ARM` (100); a DSP backend that refuses a stream
  hands it to the ARM one (D11, D22).

## D25. The memory card works in the emulator on both phones in version 1

*Owner, 2026-12-06:* a memory card given to the emulator (`--sdcard DIR|IMG`) must mount at
`/card` on the EL71 and the S75 in version 1.

*How (coordinator), so this holds without working around the EL71 card-detect gap
(`2026-12-06-el71-card-detect-polarity.md`, since [fixed upstream](emu-gaps/README.md#fixed-upstream), D13):*
- Card presence is decided by **probing the card** (power it, then CMD0/CMD8/ACMD41) at boot and
  whenever `MMC_CD` changes in **either** direction; the stock firmware never reads the detect
  pin either. A card that answers is mounted; one that doesn't is unmounted.
- The detect pin's polarity stays in the board overlay and is used only for logging and for the
  hardware check in T7.4; mounting doesn't depend on it.
- This is right on the real phones (the EL71's detect only works while the card is powered), so
  it is not an emulator special case. The gap stays open for the owner to forward.

`tools/fw89.py run --sdcard DIR|IMG` passes the card to the emulator.

## D26. Display: direct platform API, backlight levels, debug commands (T3.2)

*Coordinator, 2026-12-06, from T3.2's report and `doc/hw/display.md`:*
- **LVGL draws through `platform/display.h`** (`display_flush_async()` with a completion
  callback), not through a NuttX LCD device: one call per flushed area, no extra copy, and the
  API stays OS-agnostic.
- **`platform/` is built inside the NuttX build**, by the chip's `Make.defs` (copied there by
  `tools/fw89.py`), like `hal/`.
- **Backlight:** five levels, PMIC PWM1 = 8, 16, 28, 40, 64; the default is level 5 (0x40, the
  stock value). Switching on also enables the boost converter (PMIC LED2 = `EXTBOOST_EN`) and
  drives `LED_FL_OFF` (GPIO 43) low as a plain GPIO output; the stock firmware hands that pin to
  the TPU instead, which FW89 doesn't use.
- **Debug commands:** debug builds read `fw89 <command>` lines from the serial console after
  `bus OK` (`services/init/src/debug_cmd.c`). Tasks add their test commands to this one loop.
  Release builds have no console commands.

## D27. Key events (T3.3)

*Coordinator, 2026-12-06, from T3.3's report and `doc/hw/keypad.md`:*
- **Timing:** repeat after 500 ms, then every 150 ms, for every key except END; long press at
  700 ms (the mockups' `motion.longPressMs`) for every key, END included. END is ignored until its
  first release after power-on (the ONLINE start holds it).
- **Delivery:** `/dev/keys` returns whole `struct input_event` records (time, type, key, role,
  value); each open file has its own 32-entry queue that drops its oldest event when full.
- **Roles over names:** each board overlay maps roles to keys by the stock key codes, so a role
  is the same physical key on both phones (D20 amended).
- **Slider:** reported as the raw levels of its two switches until it's known which level means
  open (the emulator can't move it; T7.4 checks on hardware).

## D28. /data: safe updates, and small build-time NuttX patches (T3.1)

*Coordinator, 2026-12-06, from T3.1's report and `doc/hw/nor-flash.md`:*
- **Updating a file on `/data`:** write `<name>.tmp`, `fsync`, close, rename over `<name>`. A
  reader that finds `<name>` missing but a complete `<name>.tmp` finishes the rename; a stale
  `.tmp` next to a valid `<name>` is deleted. Never rewrite a file in place with `O_TRUNC`, so
  a power cut leaves the old or the new file, on `/data` and `/card` alike; sieffs's own writes
  don't need the scheme but don't break it (D67). **`lib/safefile`** does it (T3.1b): `safefile_begin/write/commit/abort`,
  `safefile_replace` for a buffer, and `safefile_recover`/`safefile_open` with a caller-supplied
  validity check for a leftover `.tmp`. If the rename fails after the target was removed,
  commit retries once and otherwise keeps the complete `.tmp` for recovery. Every file
  FW89 rewrites on `/data` goes through it, and each writer's format lets the check tell a
  complete `.tmp` from a cut-short one (mediad's queue ends with a `#FW89-QUEUE-END` line).
- **NuttX patches:** the submodule is never modified, but FW89 may carry small patches in
  `os/nuttx/patches/` that `tools/fw89.py` applies to the build copy, each listed with its reason
  in `doc/development.md`. This keeps NuttX replaceable (D4) at the cost of rebasing the patches on
  a NuttX update; a copy of a whole NuttX component in `os/nuttx/` would cost more.
- **How patches are applied:** `git apply` without fuzz, in name order, each with a header giving
  its reason; one that doesn't apply stops the build with a message to rebase it.
- **Flash facts settled:** the EL71's M58PR512LE uses command set 0x0200 (program 0x41, buffered
  program 0xE9); the S75's second chip sits at 0xA2000000 and declares no read-while-write
  partitions; FW89 never runs code from it. The crash log shares a partition with the firmware
  code, so the crash writer runs from RAM with interrupts off.

*Amended 2026-12-11 (owner, coordinator; sieffs 17ef7ff):* **`rename()` never replaces a name
that is taken.** The owner: "rename onto a taken name now returns EEXIST. FW89's file manager
already handles that as 'pick another name'". sieffs 17ef7ff refuses a taken name (`EEXIST`, or
`EISDIR` / `ENOTDIR`), as the phones' firmware does, but NuttX's VFS removed the target itself
before it called the file system's rename. NuttX patch 0007 (`0007-rename-no-replace.patch`)
leaves the target to the file system, on `/data` and `/card` alike. Callers that mean "replace"
remove the target first: `lib/safefile`'s commit unlinks `<name>`, then renames the `.tmp`, the
same two steps as before, so its recovery is unchanged. Two bugs went with the VFS's removal: a
rename onto a taken name that Files' listing did not show (made behind its back) replaced the
other file instead of asking for another name, and a rename to another case of the same name
(`a.txt` to `A.txt`) found the file itself as the target, removed it and then failed with
`ENOENT`, losing the file, on sieffs and FAT. Patch 0007 also lets FAT rename a file to a new
case of its own name. Tests: `test/host/sieffs` (the driver's rename rules),
`test/host/lib/test_safefile.c` (cut.c refuses a taken name), `test/emu/files.walk` (Files keeps
the editor open with "name taken", and `fw89 fs mv` on both drives).

## D29. DSP manager and PCM output (T3.6)

*Coordinator, 2026-12-06, from T3.6's report and `doc/hw/dsp-*.md`:*
- **Boot:** `fw89_main` boots the DSP at start in every build, from the image's own copy of the
  stream (D12): records walked, SHA-256 against the board's accepted list (emitted by boardgen as
  `fw89_board_dsp_stream_sha256[]`), mask ID checked. A refused stream is logged and nothing else
  is affected; audio is then unavailable.
- **Power:** power-down tries PW_DOWN and falls back to gating the DSP clock (the booted stream
  refuses PW_DOWN; the stock firmware gates the clock too); wake is clock-on, or reset + FAST +
  BRANCH after a PW_DOWN.
- **PCM:** 32, 44.1 or 48 kHz through a 4-block ring that starts when full, with 6 silence blocks
  before the stop sequence. Stereo through the stock stereo graph came with T5.2 (D39).
- **Volume:** 16 steps, 1 = mute, from the stock gain tables (EL71 speaker: 3 dB per step up to
  step 10, 1.5 dB above; headset 3 dB).

## D30. Telephony: GSM and GPRS after v1, on Osmocom's upper stack

*Owner, 2026-12-06* (plan: [telephony-plan.md](telephony-plan.md)):
- **Upper stack:** OsmocomBB `layer23` (GSM: mostly GPL-2.0-or-later) and `libosmo-gprs`
  (RLC/MAC, LLC, GMM, SM, SNDCP: AGPL-3.0-or-later) on libosmocore, in `services/telephony`.
  **Telephony is a build switch:** a firmware with it is AGPL-3.0 as a whole (NuttX's Apache-2.0
  and FW89's MIT code are compatible); a firmware without it stays as v1. This extends D6, which
  allowed GPL only with the owner's OK. GPLv2-only code is still never linked.
- **Layer 1 is FW89's own MIT code**, written from hardware facts (stock traces, the bsp's
  `unit/dsp/hle/gsm-l1` reference), with an L1CTL-style interface to the upper stack.
- **When:** the read-only spikes S8.1–S8.3 run now in spare agent slots alongside v1; camping,
  GPRS, SMS and calls start after v1 ships. D11's "no GSM in v1" stands.
- **Order:** register (G1), then GPRS data (G2, testable on the emulator's built-in cell), then
  SMS (G3), then voice calls (G4), then real-network features (G5) and hardware (G6).
- **Radio on real phones:** only by the owner, after emulator acceptance, in a shielded or
  licensed setup first. The IMEI is never changed.

*Update, 2026-12-06 (S8.2, `doc/spikes/S8.2-gsm-l1.md`):* FW89's own layer-1 code syncs to the
emulator's cell on both phones (power scan, FCCH, SCH: BSIC and frame number), with the stock DSP
stream. Layer 1 runs from ordinary IRQs as in the stock (no FIQ needed for idle). Idle mode is
feasible from the facts gathered; access is mapped up to the PA ramp, packet and traffic modes only
as far as the DSP command wrappers.

**Cell broadcast, 2026-12-16.** Receive subscribed topics on the serving
carrier while idle on combined CCCH and SDCCH/4. Keep subscriptions
and reassembled text in memory for this session, separate from SMS.dat.
Disabling subscriptions or changing cells clears the receiver. Deliver
only complete messages, with a page reader for longer texts. Give
dedicated, packet and random access traffic priority. SDCCH/8 on a
second timeslot needs paging group selection before it can share the
camp windows safely. See [stock scheduling](hw/gsm-l1.md#layer-1-receive-schedule).

**SIM messages, 2026-12-16.** Browse EF-SMS on demand through the existing
Layer 23 queue. Opening the SIM view cannot copy messages or change
unread flags. A separate confirmed Copy to SIM action duplicates a
complete saved text. Snapshot the ordered records before starting any
SIM work. For multipart messages, find enough free slots first, recheck
each slot and require each readback to match. Keep the phone original.
SIM writes are independent. On interruption warn the user to check the
card. Never retry or erase earlier segments automatically.
Build a temporary index after the last record so a late duplicate prevents
an ambiguous join. Release it on leaving the SIM screen.

**SMS reports, 2026-12-16.** Delivery reports are optional per draft and
requested for each segment. Store each report separately because an
eight-bit message reference wraps and can repeat after restart. Keep
Sent tied to the service centre acknowledgement. See [SMS.dat](sms-dat.md).

**Implementation update, 2026-12-16.** User GSM-off and shutdown request
IMSI detach while L1 still runs. The worker allows up to three seconds
before stopping the radio. A missing network cannot hold shutdown indefinitely.
The call UI owns one reference, including while held. A second dial is busy.
Messages asks for confirmation of the segment count before a multipart
submission. The existing single-message API keeps a one-segment limit.
A failed or interrupted submission is never automatically repeated.
See [the implementation and checks](telephony-plan.md#4-phases).

## D31. UI framework (T4.2)

*Coordinator, 2026-12-06, from T4.2's report:*
- **Keys go to apps by role** through the app manager (`ui/appmgr`), not through LVGL's keypad or
  encoder groups.
- **Only the front screen exists as LVGL objects;** a screen is rebuilt from its definition when
  it comes back to the front. This keeps the LVGL heap small (high-water mark 63 KB on the EL71,
  25 KB on the S75 over the whole uidemo walk); the heap budget drops from 384 KB to 128 KB.
- **Layering:** `services/init` may include `ui/include/` (it starts the UI and hands it the UI's
  debug commands); `ui/` may include `sdk/include/` because it implements the SDK.
- **Generated assets:** theme, icons, the idle wallpaper and the boot image are generated at build
  time from `doc/ui/tokens.json` and the boot source; fonts are Noto subsets built by
  lv_font_conv with the ranges listed in `tools/fonts/fonts.toml`. The wallpaper and boot image
  cost 556 KB on the EL71 (fonts 1.7 MB, of which CJK about 0.85 MB); compressing or drawing them
  is a later option.
- **Boot screen** stays at least 1.5 s; `noanim=1` in the test config skips it. The version string
  is a constant until the build provides one.
- **Erasing:** holding the right softkey erases at the key repeat rate (150 ms, about 6.7
  characters a second) rather than the mockup's 9.
- **Status data on the bus:** powerd, storaged and audiod publish battery, card and playback
  state; the debug command `ui-status` stays a test override (D45).

## D32. Memory card (T3.4)

*Coordinator, 2026-12-06, from T3.4's report and `doc/hw/mmci.md`; implements D25:*
- **Detect:** polarity and whether detect needs card power are board data (`[card]` in
  `boards/*.toml`: EL71 active-high, needs power; S75 active-low). The EL71 keeps `MMC_VCC_EN` on
  while the slot is empty so the detect line works; presence is still decided by probing (D25).
  Detect interrupts come from CAPCOM0 CC1 on both edges.
- **Transfers:** PL180 with PL080 DMA channel 0 (requests 6 RX, 13 TX); the stock OCR window
  0x00030000; no clock gating per operation for now (the clock phase is shared with USB, which
  will need a reference count).
- **SD throughput (2026-12-13).** Follow Recovery89's read check before using the PL180
  divider bypass. For SD cards rated for 24 MHz or more, compare sector zero at 12 and
  24 MHz. Keep 12 MHz on a mismatch or transfer error until the next probe. MMC keeps its
  12 MHz limit. Use up to 31 blocks per DMA descriptor in either direction (see
  [hw/mmci.md](hw/mmci.md#sequence)).
- **`services/storaged`** owns mounting: it starts before the bus check, probes and mounts
  synchronously at boot, then follows detect edges, and publishes `BUS_TOPIC_STORAGE` events.
  The UI's card status should come from those events.
- **FAT:** long UTF-8 names, `NAME_MAX` 255; NuttX patch `0002-fat-lfn-utf8-short-names.patch`
  (D28) fixes short names derived from UTF-8 long names. Names on `/data` are up to 126 bytes (D68).
- **Card types:** SD and SDHC in v1. MMC and RS-MMC are detected and refused (`-EMEDIUMTYPE`),
  but **the S75's slot is an RS-MMC socket, so MMC support is needed for real S75 cards:** task
  T3.4b.

## D33. Osmocom upper stack: go, and how it is built (S8.3)

*Coordinator, 2026-12-06, from [S8.3](spikes/S8.3-osmocom.md); implements D30:*
- **Go:** layer23 (`mobile`, `modem`), libosmo-gprs and libosmocore build for the ARM926 NuttX
  target and, on the host, register (with authentication) and attach to GPRS against Osmocom's
  network over `virtphy`. Nothing GPL-2.0-only is linked (`crc16.c`, `isdnhdlc.c`, `hashtable.h`,
  `jhash.h` stay out); libosmocore's milenage/kdf code is taken under BSD.
- **Build:** in every image (D66). Sources fetched at pinned commits by
  `tools/telephony/fetch_osmocom.py` into `build/osmocom-src/`, FW89's own CMake and MIT port
  layer (`third_party/osmocom/` then, in SieGSM's `third_party/osmocom/` since D90), local
  patches as files applied to copies at build time (as D28).
- **Layer-1 interface:** layer23's L1CTL protocol over an in-process transport (ring buffer plus
  eventfd). `platform/gsm-l1` stays MIT with its own API; `services/telephony` translates. Layer 1
  must send `L1CTL_GPRS_UL_BLOCK_CNF` for every uplink GPRS block.
- **Threading:** all of Osmocom in one thread (thread-local storage is compiled away on that
  basis). **Before G1 goes further,** it moves to its own task started through `os/` with a panic
  hook that logs and restarts it: layer23 calls `exit()`/`abort()` on config errors and in 355
  assertions, which today would take the phone down.
- **Budget** for a phone doing GSM and GPRS: about 0.7 MB flash, 50 KB static RAM, 2.5 MB heap
  (0.8 MB of it is the VTY command tree, which could be trimmed).

## D34. PMIC, time, battery, watchdog and switch-off (T3.5)

*Coordinator, 2026-12-06, from T3.5's report and `doc/hw/pmic.md`, `battery.md`, `rtc.md`,
`watchdog.md` ("FW89's policy"); owner decisions marked:*
- **One owner:** every PMIC access goes through `hal/pmic` under one lock (shadowed registers,
  read-modify-write and sequences); `hal/light` and `hal/pmic_audio` use it.
- **Watchdog policy** (`CONFIG_FW89_WATCHDOG`, on in FW89 builds, off in NSH because ostest's
  spinlock tests starve it): the tick toggles PM_WADOG only while a lease is valid (30 s at boot).
  A thread at priority 220 renews the lease for 2 s every 500 ms while every registered client
  has checked in within its timeout; a missed check-in is logged by name, then serving stops for
  good and the PMIC switches the phone off at its maximum window. The UI thread is the first
  client (20 s).
- **Time:** the RTC holds Unix seconds in UTC and drives NuttX's clock; after power loss the
  default is 2026-12-06. FW89 never writes the counter at start.
- **Battery:** read with the phone's own calibration from EELITE block 67 (read only), the
  board's divider and nominal gain as fallback.
- **Switch-off (owner, 2026-12-06: copy the stock trace; corrected by T3.5b):** T3.5's reading of
  the trace was incomplete. Both stock firmwares write SUPPLY_ENABLE_1 = 0x0D, switch the
  backlight off, drive PM_CHARGE_UC low, request POWER |= POWEROFF, and fall back to toggling
  PM_WADOG every 112.5 ms; the S75 doesn't keep its 2.2 s toggle (`doc/hw/pmic.md` facts 9–15).
  FW89 does exactly that on both phones. The next start's turn-off reason (6 register, 7 watchdog)
  shows which step cut the power.
- **Charging (owner, 2026-12-06; facts from T3.5b, `doc/hw/charging.md`):** the stock firmware
  has no charging algorithm: the PMIC charges by itself. The stock only detects chargers
  (IRQ_STATUS_1 bit 0 charger, IRQ_STATUS_2 bit 4 USB supply), clears CHARGE_CONTROL bit 3 on a
  supply short or unexpected charging, and sets a charge current only during USB negotiation.
  FW89 does the same monitoring and nothing more: it never sets a charge current or bit 3, never
  drives PM_CHARGE_UC high, and `hal/pmic` refuses whole-register CHARGE_CONTROL writes. PMIC
  overtemperature switches FW89 off, as the stock treats it as fatal. Charge-only start mode is
  powerd's (T4.3).
  *Corrected 2026-12-14 (D98):* the premise was wrong: the stock does run a charging state
  machine (`doc/hw/charging.md` facts 28–51). Superseded for the current and PM_CHARGE_UC: FW89
  now charges as each phone's stock does, once that phone is decoded (D98). Bit 3 is still never
  set.
- **Test hook:** `hold=1` in the test config keeps the shutdown screen up instead of switching off.

## D35. Pixel fonts and pixel-art icons on the S75

*Owner, 2026-12-06:* the anti-aliased Noto text and the vector icons scaled down to the S75's
132x176 screen don't look good. **The compact density (S75) uses exact pixel fonts and pixel-art
icons;** the regular density (EL71) keeps the approved Noto fonts and Phosphor icons.
- **Pixel fonts:** bitmap fonts drawn for their size, shown at their native size with 1 bit per
  pixel (no anti-aliasing, no scaling), for every compact type style. Licences as D6 (OFL, MIT,
  BSD first). Where no pixel font exists for a script, the task proposes the fallback.
- **Pixel-art icons:** drawn pixel by pixel at each compact icon size (status 10, inline 12,
  list 14, menu 18, hero 32), never scaled from vectors. FW89's own MIT artwork unless a
  permissive pixel set fits; same icon names as the Phosphor set so the UI code doesn't change.
- **Approval:** the owner approves a sample sheet of the S75 screens before the firmware switches
  (T4.2b), as with the mockup (D11).
- **Approved (owner, 2026-12-06,** from the comparison page of all 37 screens): **Ark Pixel**
  10/12/16 px (OFL) for Latin, Greek and Cyrillic, with FW89's own added glyphs; Fusion Pixel 12
  (OFL) for CJK in every style; misc-fixed (public domain) for Hebrew and Arabic, ten Arabic glyphs
  from Unifont (OFL); FW89's own clock digits and all 73 pixel-art icons as drawn. Softkey labels
  (captionStrong) stay regular at 10 px so "Switch off" fits; Arabic may reach 2 px past caption
  lines. Terminus was the rejected alternative (wider, truncated softkeys).

## D36. GSM test setup (S8.1)

*Coordinator, 2026-12-06, from [research/emulator-gsm.md](research/emulator-gsm.md); for the
telephony phases of D30:*
- **Networks:** G1 starts on the emulator's built-in cell, compared with the stock GSMTAP capture;
  authentication, A5/1, TMSI and paging are tested on Osmocom, run natively by `tools/gsmnet`
  with the bts project's patched osmo-sgsn (the packaged one fails GPRS attach). Only one Osmocom
  network runs per machine (fixed ports), so G-phase tasks don't run them at the same time. A
  GGSN (PDP, internet) runs since 2026-12-14, when development moved to a VM with
  `/dev/net/tun` and an SCTP kernel (research/emulator-gsm.md §1.2).
- **What FW89 announces** until the emulator gaps are fixed: GPRS only (no EGPRS), A5/1 (since
  2026-12-11 really: `third_party/osmocom/patches/gmm-ms-capabilities.patch` replaced
  libosmo-gprs's test vector with GPRS multislot class 1, GEA/0 only, no DTM, 8PSK, HSCSD or
  UMTS, decoded by `test/host/osmocom/test_ms_capability.py`; class 1 because the layer 1
  receives and sends on one timeslot); on the circuit-switched side A5/1 only since 2026-12-11
  (`patches/mobile-no-a5-2.patch`: the mobile app offered A5/2 in Classmark 2, which 3GPP TS
  43.020 forbids; A5/3 stays off, layer 1's A5/3 key layout is not verified;
  `test/emu/telephony.py --both` decodes the classmarks on the air); test
  calls use FR or EFR. The stock phones' capabilities are in `doc/hw/radio-capabilities.md`
  (multislot class 10, GEA/1–3, EL71 A5/1 only).
- **Nothing from `bts/` is copied** (it has no licence file): `gsmnet.py` renders its templates
  into `build/gsmnet/` and runs its tools unmodified from the emulator checkout.

## D37. Built-in sample music

*Owner, 2026-12-06: "Put some test files in the firmware too for each format."*
- The flash images FW89 hands out (`tools/fw89.py flash`, release and debug) preload `/data` with
  one sample per supported format, so music plays with no card: MP3, AAC (M4A), WAV, AMR, FLAC and
  OGG Vorbis, in `/data/music/samples/`. `--no-samples` leaves them out.
- The samples are FW89's own: original music synthesised by a committed generator
  (`tools/samples/`), MIT/CC0, encoded with the container's encoders. The encoded files are
  committed (each under 512 KiB) so builds don't need the encoders. They carry tags (one Latin,
  one Cyrillic, one CJK title among them) and two have embedded cover art, to exercise mediad.
- The player's library includes `/data/music` as well as `/card`.

## D38. Hardware testing: RAM boot and flashing

*Owner, 2026-12-06: "Let's also come up with the safest hardware check, I don't want to break my
phones."* Coordinator's plan, in `doc/tasks/T7.4-hardware-checklist.md` and T7.5. Since the
per-phone Flasher kits ([D93](#d93-per-phone-flasher-kits-and-built-in-audio),
[D95](#d95-flash-images-answer-the-bootcores-service-hook)) a phone may run an installed image;
the first plan's rules that every check runs from RAM before any flash write and that one phone
stays on stock are gone. What still holds:
- **RAM boot.** The phone's boot ROM loads programs over the serial cable; the bsp's
  `boot.sh` and preloader (validated on hardware) set up SDRAM, load a payload and run it. FW89
  has a RAM-boot build (T7.5) that runs entirely from SDRAM and writes the phone's flash only in
  the stock FFS volumes (amended 2026-12-11 below); taking the battery out returns the phone to
  the stock firmware.
- **Flashing: never a full fullflash,** never touching BCORE, EELITE or EEFULL. Installs go
  through the per-phone Flasher kits for the owner's web-tools flasher (D93), which preserve the
  bootcore, EEPROM and user volumes. Backups are reads with the same tool.
- **What RAM boot still touches:** the PMIC and peripherals. FW89's RAM-boot build writes only
  PMIC registers and values the stock firmware writes (audited list in T7.4), starts at the lowest
  backlight and volume levels, never touches charging, and runs with the charger unplugged.
- **Risk rule (owner, 2026-12-06: "if anything is risky I would rather not do it"):** every
  hardware step is labelled with its worst case. A step whose worst case is worse than "take the
  battery out and the phone is exactly as before" — charging, a PMIC write or level the stock
  doesn't use, a speaker or backlight level above the stock's — is listed as optional with its
  risk, and happens only if the owner asks for it after reading that.
- **Cable:** the owner's PL2303 USB-serial adapter. UART boot and the console must work at speeds
  a PL2303 handles (the bsp's default 1,625,000 baud may not be; T7.5 states the tested fallback,
  for example 115200 or 921600, and the load time at each).

*Amended 2026-12-10 (owner), after the S75 RAM boot printed `storaged: mounted /card read-only`:
"card was read-only, that was not intended."* RAM-boot images read and write the memory card as
a flash image does; card writes are no longer an optional step. The read-only card and the
`--card-write` build that wrote it are gone (one image per screen size and build type, D66, D84).

*Amended 2026-12-10 (owner): "let's also build EL71 with GSM on".* RAM-boot images start the
radio: layer 1 and the Osmocom stack run as in a flash image, on every board (one image per screen size
and build type, D66, D84, so no GSM variant). The radio's rails are written with the stock's four
values only, the same on the EL71, S75 and S68 (RF_VOLTAGE 0x12 and 0x1A, RF_ENABLE 0x01 and
0x03, traced on a network start, [hw/pmic-stock-writes.md](hw/pmic-stock-writes.md) S-RF); the
SIM's supply was already on the list (SUPPLY_ENABLE_1 0x0D). **Receive only, for now:** (as written
2026-12-10; since G6 the transmit power is the stock's from the phone's own calibration,
[hw/gsm-l1-calibration.md](hw/gsm-l1-calibration.md) facts 27–38, and transmitting is the owner's
switch below) a RAM-boot image transmits
nothing (layer 1 refuses every transmitting request and programs no transmit window) and doesn't
write the SIM (only reading commands reach it). It finds the network, reads the system information
and the SIM and camps without registering; calls are refused. This keeps D38's risk rule: battery
out, and the phone, the SIM and the network's records are as before. Transmitting needs the
transmit power from the phone's own EEPROM blocks, the way the stock builds it (G6), and the
owner's go. `fw89 radio off|on` on the debug console stops and restarts layer 1 without a rebuild.

*Amended 2026-12-10 (owner), after the owner's S68 RAM boot couldn't see /data and /cache and FW89
could find its second flash die by reads only. Asked "Reading the flash chips' own ID would need
flash commands, which RAM boot forbids (D38). Do you want to allow a read-only ID probe anyway?",
the owner answered: "Yes".* RAM-boot images may read the flash dies' identification, once at
boot, and nothing else. Exactly three commands are allowed, each a 16-bit write to the die's
window ([hw/nor-flash.md](hw/nor-flash.md) facts 22–26):
- **0x98, CFI Query,** at word 0x555 (byte offset 0xAAA), then reads of the query words;
- **0x90, Read Identifier,** at the die's base, then reads of the manufacturer and device words,
  only for the Intel/ST command sets 0x0001, 0x0003 and 0x0200 (as the stock firmware);
- **0xFF, Read Array,** at the die's base, after each of the two.

They come from one routine, `hal_boot_flash_id` (`hal/src/boot/flash_id.S`), run from SRAM with
IRQ and FIQ masked, from `hal_boot_ebu_ram()` before anything reads the flash (before the FFS
mounts): CS0's die through CS4 at 0xA0000000 and CS2's through CS6 at
0x90000000, as the stock probes them, each window's write protection lifted only around the call.
Never program, erase, (un)lock, lock-down, clear or read status, suspend, or write a configuration
or protection register. `tools/ramboot/check_flash_writes.py` accepts this one routine by name
and command set (every store in it a `strh` of 0x98, 0x90 or 0xFF set by the instruction before)
and fails on any other command or unprovable store there.

*Amended 2026-12-11 (owner): "let's switch the RAM boots to support writes, I'm confident enough
in sieffs now."* RAM-boot images mount the phone's own FFS volumes, `/data` (FFS_0), `/cache`
(FFS_1) and `/config` (FFS_2), **read-write on the phone's flash**, with sieffs (D67), instead
of D68's first copy-on-write overlay in RAM. Taking the battery out no longer returns the FFS's contents to what they
were: a file FW89 wrote stays, and the stock firmware sees it at its next start. The kit says so
and asks for a fullflash backup before the first write-enabled RAM boot ([ramboot.md](ramboot.md),
"Writing the FFS"). What may be written, and how that is enforced:
- **Only the stock FFS volumes' erase blocks,** listed per board in `boards/<board>.toml`
  `[[stock_ffs]]` (start, blocks; checked by boardgen to lie in the data region, on erase blocks,
  without overlap) and compiled into `fw89_board_stock_ffs[]`. `hal_cfi_writable()` is that list in
  a RAM boot (the data region in a flash image). Every NOR driver entry that unlocks, locks,
  programs, erases, suspends or resumes returns `HAL_CFI_ERR_REFUSED` outside it before sending a
  command, and `hal_cfi_put()`, the one routine that stores to the flash and lifts a window's
  write protection for that one store (IRQ masked), stops the phone (`hal_panic`) on any command
  but Read Array, Query, Read Identifier, Read Status and Clear Status outside it;
  `flashmap_check()` panics the same way.
- **The EBU keeps every flash window write-protected;** `hal_boot_ebu_ram()` adds CS4 as CS0's
  asynchronous alias, as a flash image has it. The MMU maps the code banks (BCORE to apps) read-only
  and the data banks uncached and writable, as a flash image does.
- **`tools/ramboot/check_flash_writes.py`** (replaces `check_flash_free.py`) fails the build unless
  `hal_cfi_put` calls `hal_cfi_writable` before its one halfword store and can panic,
  `hal_cfi_writable` reads `fw89_board_stock_ffs`, no FW89 source but the NOR driver and the boot's
  EBU set-up names an EBU window register, and the ID probe is as above; the flash-boot EBU set-up,
  read configuration register writes, `up_progmem`, MTD flash writers, the crash log's writer and
  stock code stay denied.
- **Read-while-write:** a volume that shares a flash partition with what FW89 reads of the stock
  firmware while it runs (EELITE's calibration and the MIDI bank in fw and stock; the DSP stream
  no longer, D12 amended 2026-12-14) is mounted read-only (`data: FFS_<n> shares a flash partition with <region>: read-only`); on the
  three boards none does. Reads of the volumes go through the MTD's lock, as programs and erases.
- **Still forbidden:** any write outside those blocks (BCORE, EELITE, EEFULL, the firmware, the
  apps and crash log regions), lock-down, protection and configuration register writes, burst
  mode; the radio stays receive-only and the SIM unwritten (G6); the stock-only PMIC allow-list
  and charging rules are unchanged.

No build variant (D66): a read-only RAM boot, if the owner wants one again, would be a runtime
switch (the mount option `ro` exists in the sieffs glue), not a second image.

*Amended 2026-12-11 (owner): asked to approve the transmit switch below, the owner answered
"Approve the switch and start" (start: the calibrated power ramp, G6). Receive-only stays the
default; transmitting needs the owner's `fw89 radio tx on`.* A run-time transmit switch for RAM-boot images, off by default:
- **The switch:** `fw89 radio tx on|off` on the debug console (debug images only) sets the key
  `transmit` of the settings namespace `telephony` on the phone's `/data`. It is read at the next
  start, never by itself: nothing changes until the owner sets it, and a RAM boot without the key
  stays receive-only. `off` takes it back. Flash images keep transmitting by default (the emulator's
  tests), with the same key to turn it off.
- **Refused, at the command and again at every start**, when the phone's own IMEI was not read
  from the flash OTP or, since 2026-12-18, the EEPROM (the test IMEI is never sent from a phone), or when its transmit calibration
  fails `l1_tx_cal_check()`: EELITE 1-3 (APC DAC tables, 0x334 bytes), 5 (PCL map, 0x100/0x200/
  0x400), 6 (ramp profiles, 32 bytes each), 7 (channel corrections, 0x3CC/0x798/0xF30), 15
  (0x0C), all version 'K', and 27 (AM loop, version 1, 0x1C), with every profile block 5 names for
  GSM 900, DCS and PCS inside block 6 ([hw/gsm-l1-calibration.md](hw/gsm-l1-calibration.md) facts
  18-23). The console says which: `telephony: transmit refused (<why>, block <id>, <-errno>)`.
- **What transmits when it is on:** location update, calls and SMS over the stack (`location-
  updating` in the configuration follows the switch at every start); no PDP context in a RAM boot.
  The SIM stays read-only (no SIM write is added: the location update's LOCI write is refused and
  the registration completes without it: two RAM boots of the S75 in the emulator, the first
  receive-only until `fw89 radio tx on`, the second registered with `sim: refused INS 0xD6`). Without
  the setting, `ramboot_test.py` still finds 0 uplink bursts on the air.
- **The transmit power, G6 (2026-12-11), the owner's "start the calibrated power ramp":** every
  burst's ramp is now the stock's, from the phone's own EELITE blocks at run time
  ([hw/gsm-l1-calibration.md](hw/gsm-l1-calibration.md) facts 27–38): the ordered level clamped to
  the band's limits by the stock's table, the profile by level, set (slider, RF_ANT_DET),
  temperature and battery state, the channel's correction of the top, written to the TPU's ramp
  RAM at each transmitting frame's start as the stock's slot 0; R6 sub-registers 4–7 carry the AM
  loop's block 27 pairs ([hw/gsm-l1-rf.md](hw/gsm-l1-rf.md) facts 25–26); R3 stays the stock's
  constant 0x3F81. The access burst takes MS_TXPWR_MAX_CCH; an order on a channel applies from the
  next reporting period in 2 dB steps (45.008; the stock's own rule not found). The level and TA
  reach layer 1 now: FW89 read `L1CTL_PARAM_REQ` without its header before G6, so neither ever
  arrived. `test/emu/tx_power_test.py` finds FW89's init telegrams, burst telegrams, their times
  and the ramp RAM equal to the stock's on the EL71 and S75 (DCS 512, GSM 900 30). Not done: multislot ramps (one timeslot's ramp only) and power control steps in the
  emulator ([emu-gaps/2026-12-11-no-power-control-orders.md](emu-gaps/2026-12-11-no-power-control-orders.md)).
  The S68 stays refused (no block 27; its HD155165BP's power control unknown). The switch's
  default and its refusal rules are unchanged. Recommended: the owner switches it on only in a
  shielded box or a licensed test setup, never on a public network, with the IMEI unchanged
  (`tmp/NEXT-gsm-tx.txt` of G6 says what to run).
- **The board temperature (2026-12-11).** Asked "Should FW89 read the temperature sensor so transmit
  power follows the stock exactly?", the owner answered "yes". FW89 reads the stock's AMC channel 3
  (the NTC beside the VCXO, +M_0 −M_9 with the 120 µA source, stock-traced ADC_CTRL values only)
  every 30 s under the ADC's lock, converts it with the phone's EELITE 67 type 3 entry and the
  stock's NTC table, and runs the stock's monitor with block 15's thresholds for the ramp's
  temperature state ([hw/battery.md](hw/battery.md) facts 28–36; [hw/gsm-l1-calibration.md](hw/gsm-l1-calibration.md)
  fact 28). The table is stock data: `fw89img build-flash` copies it from the base into the stock
  region (`ntc-table`, found by shape and SHA-256, never committed); a RAM boot finds it in the
  stock firmware. Without the entry, the table or acceptable thresholds the state stays 0 and
  `fw89 telephony report` says why. No SDK change: `fw89 power-info` and the report print it.
  In the emulator the stock's own reading is a stale code (243.0 K, state 0,
  [emu-gaps/2026-12-11-stock-temperature-stale.md](emu-gaps/README.md#fixed-upstream)), so
  `tx_power_test.py` compares the ramps with the input set to what the stock reads and checks FW89
  alone at about 22 °C (state 1) and 63 °C (state 2).
- **The AFC start value from the VCXO temperature (2026-12-11).** Asked to "compute the AFC start
  from the VCXO temperature" the stock's way instead of the fixed AFCVAL 0x4800, the owner answered
  "yes". At layer 1's start and for every cell search FW89 reads the temperature (the board
  temperature above: the stock's VCXO channel reads the same sensor), evaluates the phone's
  oscillator model from EEFULL 5439 and maps it through EELITE 306 (or EEFULL 5437's fixed value)
  to AFCVAL, written with ENAFC as the stock writes it, on all three phones
  ([hw/gsm-l1-rf.md](hw/gsm-l1-rf.md) facts 27–34). EEFULL is read only (a new `eefull_read`); the
  stock's learning writes 5439's accumulators and resets a bad 5437, FW89 writes neither. Missing
  or refused blocks, a falling curve or no temperature keep 0x4800, and `fw89 telephony report`
  says why (`telephony: l1 afc …`). No AFC tracking after the FCCH and no learning yet. No SDK
  change.
- **S68 emulator tests expect receive-only until its transmit power chain is known (G6
  amendment, 2026-12-11, owner: "yes").** Since G6 the S68's flash image prints `telephony:
  transmit refused (calibration, block 27, -2)` and never registers in the emulator, which is
  right; its tests that waited for the registration failed. They now take what the boot says at
  start (`test/emu/uidemo.py` `transmits()`: `telephony: transmit on`, or `off` / `refused (...)`)
  and, for a boot that may not transmit, expect the receive-only state: the cell found and camped
  on (`telephony: unregistered <operator> signal <n>`; the status bar shows the cell's name with
  every bar dim, as for no service, doc/ui/README.md "Status bar"), the
  system information and the SIM read, the refusal printed once, no uplink burst on the air and
  no registration (`test/emu/telephony.py`); the screenshots wait for the cell camped on instead
  of the registration (`uidemo.wait_registered`), and every other check runs as before. No board
  name is in the tests: once the S68's transmit facts exist and its start says `transmit on`, its
  tests take the full registration checks again. The refusal rules and the switch are unchanged.
- **The switch in the UI (2026-12-18, owner-approved task).** Menu → Developer → GSM transmit,
  in every image (release ones too, so it no longer needs the debug console), sets the same key
  `transmit` through `TELEPHONY_REQ_TRANSMIT` (SDK 0.48 `fw89_telephony_transmit_get`/`_set`),
  with the same checks and console lines as `fw89 radio tx`. Its line says the kept setting and
  this session at once: *On*, *Off*, *On after restart*, *Off after restart*, or why this start
  refused it (*Refused: no calibration*, *Refused: IMEI not read*). A refused "on" shows a dialog
  that says why and changes nothing; a change that differs from this session offers a restart
  (`fw89_restart`, the END menu's Restart); nothing is switched in the running session.
  `test/ui/transmit.walk` and `test/emu/transmit_test.py` (EL71 and S75 off and on across
  restarts; the S68's real refusal, no fault injected) cover it. The defaults and the refusal
  rules are unchanged.

*Amended 2026-12-18 (owner): "And default to TX on."* Every image transmits by default, RAM boot
included: the key `transmit` defaults to on everywhere, and FW89 no longer builds any image with
`SIEGSM_RECEIVE_ONLY` (the RAM-boot images' layer-1 request refusal and read-only SIM are gone;
the switch stays in siegsm, unused). A RAM boot now registers, takes calls and SMS and attaches
GPRS as a flash image does, so the earlier risk-rule argument "battery out, and the network's
records are as before" no longer holds for it; the owner's switch is the way back. Unchanged: the
refusals at the command and at every start (no IMEI of the phone's own, transmit calibration
failing `gsm_l1_transmit_check()`), Developer → GSM transmit and `fw89 radio tx off`, all read at
the next start. A session that doesn't transmit still camps without registering, without
location updating or a PDP context. `ramboot_test.py` follows the start's `telephony: transmit`
line as the other tests do (`uidemo.transmits()`): registration and uplink on the air when on
(EL71, S75), the receive-only checks when off or refused (the S68, no block 27).

*Amended 2026-12-11, the AMD command set, after the owner's S75 printed `flash id: cs0 0000:0000
cfi 0002 32 MiB, cs2 0000:0000 cfi 0002 32 MiB` and `data: FAIL probe no CFI flash`.* That phone
has the Spansion S29WS256N (CFI command set 0x0002, [hw/nor-flash.md](hw/nor-flash.md) facts
27–36), which the driver didn't drive, so the FFS mounted read-only. The writes above cover it now,
with the same limits:
- **The ID probe** (`flash_id.S`) reads an AMD die's ID with the stock's autoselect: 0xAA at word
  0x555, 0x55 at word 0x2AA, 0x90 at word 0x555, the manufacturer and device words 0x01 and 0x0E,
  then Reset (0xF0). `flash id:` prints `0001:227e:2230 cfi 0002 32 MiB`. `check_flash_writes.py`
  accepts 0xAA and 0x55 there only as AA, 55, 90 in a row, unconditional and without a branch.
- **Programs and erases** use the stock's sequences on the S75 (fact 33): the write-buffer program
  (unlock, 0x25 and the word count at the program address, at most 32 words, the data, 0x29 at the
  sector), the word program (unlock, 0xA0, the word), the sector erase (unlock, 0x80, unlock, 0x30
  at the sector), every unlock cycle at the sector's own address + 0xAAA and + 0x554. The driver
  waits on the DQ6 toggle, fails on DQ5 with Reset (0xF0), and on a write-buffer abort (DQ1) with
  the abort reset (0xAA, 0x55, 0xF0); it reads the data back after a program and checks an erased
  sector is blank. No suspend: the S75's volumes share no bank with what FW89 reads (fact 31).
- **S75 stock mounts, 2026-12-16 (D38 approval of 2026-12-11).** The owner's installed
  a6dabccb reported 228, 16 and 46 protected sectors respectively. Before mounting each
  eligible stock volume, FW89 checks each physical sector. On S75 0001:227E:2230 it may
  clear a volatile DYB only on a protected sector wholly within a single stock volume.
  [Stock sequence and evidence](hw/s75-flash-boot.md). Any remaining protection or
  failed check keeps the volume read-only. Shared banks and globally read-only mounts
  skip clearing. Pooled storage and ordinary program/erase paths never request it.
  PPBs, the PPB lock, lock register, password and Secured Silicon remain untouched.
  Installed S75 startup sets volatile read timing separately (D84).
- **Every AMD cycle goes through `hal_cfi_put()`,** which asks `cfi_amd_allowed()` for each cycle
  on an AMD die's window and stops the phone on anything that isn't part of the ID, program, erase,
  reset or single-sector DYB clear sequences above, and on any program data, write-buffer word
  or confirm, or sector erase outside `hal_cfi_writable()`. `check_flash_writes.py` checks that
  `hal_cfi_put` calls it
  before its store, that it calls `hal_cfi_writable`, and that no `cfi_amd_*` function stores a
  halfword itself. `test/host/flashmap` runs the driver against a model of the chip.

*Amended 2026-12-11 (owner), the IMEI: "Read the actual IMEI from OTP".* Every image, RAM boot
included, reads the IMEI from the OTP of CS0's die once at boot ([hw/imei.md](hw/imei.md)):
- **Where and when:** `hal_boot_flash_otp` (`hal/src/boot/flash_otp.S`) right after CS0's ID probe,
  from SRAM with IRQ and FIQ masked, MMU and caches off and nothing fetching from the flash:
  `hal_boot_ebu()` through the slow alias CS4 (a flash image; CS0 itself off at that point),
  `hal_boot_ebu_ram()` in its probe. The alias's write protection is lifted only around the ID
  probe and the read. The bytes stay in SRAM (`hal_boot_otp()`); platform/imei decodes them.
- **Commands, read-only:** an Intel/ST die (command sets 0x0001, 0x0003, 0x0200): CFI Query (0x98),
  protection register words 0x8A–0x8D, Read Array (0xFF). An AMD die (0x0002): the Secured Silicon
  entry (0xAA, 0x55, 0x88), the customer part's words 0x80–0x83, the exit (0xAA, 0x55, 0x90, then
  0x00). Both are the stock's (hw/imei.md facts 7 and 8). The die is in read-array mode afterwards.
  Any other command set: nothing is sent and the IMEI is unknown.
- **Never written:** no OTP or protection register program, no lock, no PPB/DYB, no Secured
  Silicon program. `check_flash_writes.py` checks the routine as it checks the ID probe (only
  those commands, every store a `strh` after the `mov` of its command, the AMD unlocks only as
  AA, 55, 88 or AA, 55, 90, 00), and the RAM-boot emulator test allows CS0 exactly one more CFI
  Query or one Secured Silicon entry. `hal_cfi_put()`'s guard is unchanged: the NOR driver still
  refuses the Secured Silicon commands.
- **Not valid, not used:** an OTP that is blank, not BCD, or whose byte 7 holds a wrong Luhn digit
  gives "IMEI unknown" (About says "Unknown", the console says why) and the network stack keeps
  its old test IMEI 358900000000890.

*Amended 2026-12-18 (owner): "Also add a fallback IMEI detection from EEPROM if current detection
comes out empty."* When the OTP gives no IMEI (blank, not read, not BCD, a wrong check digit),
every image takes the stock's own encrypted copy: EELITE 76, else EEFULL 5009
([hw/imei.md](hw/imei.md) facts 15–20), read only.
- **The cipher is stock data:** its two nibble tables and 8 keys are found in the board's fullflash
  at build time by the code pattern around them (`tools/imei_cipher.py`, generated into
  `fw89_imei_cipher.h` as D124 bundles stock data), checked against one hash and by decrypting
  that fullflash's own 76 and 5009 into valid IMEIs; nothing of them is committed. A build
  without the fullflash has no cipher, and the EEPROM says "no cipher".
- **Accepted only when valid:** both checksum bytes, 14 decimal digits, byte 7 the Luhn digit.
- **Used as the OTP's would be:** it unlocks transmit (the refusal above becomes "no IMEI from
  the OTP or the EEPROM"), it goes to the stack, About shows it with its source ("… (eeprom
  76)"), and the boot banner and `telephony: imei <digits> (eeprom 76)` say where it came from.

*Amended 2026-12-12 (owner): "The PMIC (Dialog) can be absolutely any revision; the stock firmware
works with every revision of the power chip, all quirks are visible in the firmware; better to
repeat it 1:1."* FW89 handles every PMIC identification as the stock does, on every board
([hw/pmic.md](hw/pmic.md) facts 16, 24–36):
- **Every identification is accepted.** FW89 derives the stock's type from it (`hal_pmic_type_of()`:
  0x84, 0x04, 0x85, 0x05, 0x86 → 0–4, on the EL71 also 0x06 → 5, anything else the unknown type
  0xF) and runs on with any of them, as the stock does; the start log names the type. Before, an
  unknown part got no PMIC write in RAM boot and was reported as not supported, and the S68 took
  0x06 as known, which its stock doesn't.
- **The values that depend on the type come from one table** in the PMIC's owner
  (`hal/src/pmic/pmic_type.c`), used by every PMIC user (light, radio rails, SIM supply, audio,
  switch-off, SUPPLY_CONTROL_1 at start) and by the RAM-boot allow-list. On the S75 and the S68
  nothing the stock writes depends on the type. On the EL71 LIGHT_CONTROL, RF_VOLTAGE,
  SUPPLY_ENABLE_1, SUPPLY_CONTROL_1 at start and SWITCH_MUX_5's mask do (types 0/1, 2/3, 4/5 and
  unknown).
- **The RAM-boot allow-list is per identification** (`hal_pmic_allowed(id, reg, value)`): the
  traced values where every type gets the same, and for the type-dependent registers the type's
  own values from the stock's code with addresses, since no trace can show another type. Writes
  are still refused if the identification couldn't be read.
- Still not copied for any type (as for type 2 before): the parts of the stock's start-up image
  for registers FW89 doesn't otherwise write (pmic.md fact 5; `fw89 sim pmic-stock` writes three
  of the S75's and S68's, the same for every type); VLPREG and the PMIC's SLI, which FW89 doesn't
  use (facts 31, 34).

*Amended 2026-12-12, hardware kit serial speed.* Keep the BSP preloader for SDRAM setup
and load a second stage in SRAM for full RAM builds. Reuse flasher89 framing with RAM-only
commands, 64 KiB blocks and XXH32 readback. No flasher89 flash commands are linked. The
stock preloader remains available with `RAM89=0`. See [ramboot.md](ramboot.md#hardware-kit-serial-upload).

*Amended 2026-12-13 (owner), S66: "switch the main fw89 to rw".* The S66 RAM image writes the
three stock FFS volumes as the installed S66 image does, mounted at `/data`, `/cache` and
`/config`. The owner holds two matching 32 MiB reads of this handset. Its guards:
- The NOR driver checks every store against `hal_cfi_s66_ffs()`, which covers only A0260000–A0800000
  and A1800000–A2000000. In a RAM boot `hal_cfi_s66_pool()` stores nothing (the audit's
  `--s66-ram` mode checks this), so the installed image's pool sectors stay out of reach.
  Those sectors hold the running stock firmware.
- The MMU maps everything outside those two ranges read-only, so a stray store faults.
- Erase drives (`fw89_storage_reset()`) returns `-EPERM`, and a pooled FW89 drive found at
  start mounts nothing.
- `test/emu/sgold_storage.py --ram` writes, restarts, reads back and removes a file on each
  volume. It requires the bytes outside the FFS ranges to be unchanged.
Physical program and erase timing, protection and power loss on this chip remain untested
(emulator gaps `2026-12-06-cfi-flash-instant-operations.md`, `2026-12-06-ebu-flash-write-protect-ignored.md`,
since [fixed upstream](emu-gaps/README.md#fixed-upstream)).

## D39. Audio service (T5.2)

*Coordinator, 2026-12-06, from T5.2's report and `doc/audiod.md`; extends D29:*
- **Output:** audiod always feeds the DSP stereo, at the source's rate family (32, 44.1 or 48 kHz),
  resampled with SpeexDSP (BSD-3, fixed point, quality 4; quality 3 would halve the cost if needed).
  The stock stereo graph is chosen by output, channel count and rate.
- **Buffering:** a reader thread with 256 KB read-ahead and a 2 s PCM ring; playback is gapless.
  A 1.2 s stall of the system gives no underrun.
- **Priorities:** every PCM writer runs above the UI; audiod's threads are output 180, reader 170,
  decode 160, service 150.
- **EQ:** 5 bands (150/400/1000/2500/6000 Hz), presets; flat bands cost nothing.
- **Routing:** accessory detection follows the stock codes; unplugging the headset pauses and moves
  output back to the speaker. The call focus slot is reserved for telephony (D30).
- **Acceptance in the emulator:** the pipeline match is measured on the EL71's flat 32 kHz headset
  graph, and on the S75 through the graph's fitted response (its stock graph is a band-pass).

## D40. Apps stay built in for v1 (S9.1)

*Owner, 2026-12-06: "if it is significant I don't want to do this, this can wait until later";
measured in [S9.1](spikes/S9.1-app-load-speed.md):*
- Small apps (2–8 KB of code) would open 60–75 ms later from `/data` and 120–290 ms later from the
  card, on top of the 230–420 ms any app open takes now. A player-sized app with its decoders would
  open 0.4–0.9 s later from `/data` and 1.2–5 s later from the card with NuttX's loader, which reads
  each symbol from the file separately. Loaded code runs as fast as built-in code; it keeps its code
  in RAM.
- **Decision: significant for the player, so everything FW89 ships stays built in; T7.3 (the ELF
  loader) stays after v1.** If it goes ahead: install apps into `/data`, read each file once instead
  of NuttX's per-symbol reads (estimated 60–110 ms for a 300 KB module from `/data`), fix NuttX's
  `up_coherent_dcache` length bug on ARM926 and the missing `R_ARM_REL32` relocation, and build
  modules with `-mlong-calls -fno-optimize-sibling-calls`. The measurement code stays on branch
  `fw89-loadspeed`.

## D41. Player and mediad (T5.4)

*Coordinator, 2026-12-06, from T5.4's report and `doc/mediad.md`:*
- mediad runs as a service (priority 90, 16 KiB stack): indexes `/card` and `/data/music`, rescans
  on card changes, owns the queue and drives audiod gaplessly. The library cache lives in
  `/data/cache/mediad`; saved playlists in `/data/music`. The queue is saved on pause and stop,
  on changes while stopped, and every 60 s while playing.
- Bus: `MEDIAD_REQ_PLAY` (0x0310) resumes the queue's current song where it stopped. audiod EQ
  presets 6–8 are pop, jazz and classical.
- SDK 0.2: `fw89/media.h`; the SDK's 15 volume steps map onto audiod's 0–20 with rounding.
- Up on the idle screen with nothing queued plays All songs from the first; closing Music in the
  switcher pauses playback and keeps the queue.
- Open: lossy 44.1 kHz stereo files match the host render at about 0.95–0.965 in the EL71
  emulator (mono and resampled files 0.996–1.0); to be explained (audiod/decoders). The equalizer
  curve, album thumbnails (SDK list rows with images) and a value column in option sheets are
  missing against the approved design.

## D42. RAM-boot builds (T7.5) and the first S75 hardware runs

*Coordinator, 2026-12-06, from T7.5's report (`doc/ramboot.md`) and the owner's runs:*
- RAM-boot builds (`tools/fw89.py build --ram`) run FW89 on hardware without a flash install
  (D38). Their guarantees: flash writes only in the stock FFS volumes (D38 amended 2026-12-11),
  PMIC writes limited to the stock's values (`hal/src/pmic/pmic_allow.c`), lowest backlight and
  volume. `ramboot_test.py` is part of check.sh.
- RAM and flash builds write the stock's whole value 0x1D for SUPPLY_ENABLE_1
  (`hal/src/pmic/pmic_audio.c`); a read-modify-write would give 0x3F, which the stock never
  writes.
- **Hardware, owner's S75 (SW v47), 2026-12-06:** chip_id (SCU_CHIPID 0x1B10, revision 0x10, no
  secure boot), the bare payload (SDRAM, PMIC watchdog) and full FW89 load and run. The cable is an
  FT232R. The bsp host's speed switch races the adapter's FIFO (`drain()` returns before the bytes
  leave); with a 20 ms pause (owner's local copy only, reported for the bsp) 460800, 614400 and
  921600 work; 1228800 doesn't (the FT232R makes 1.2 MBd). Findings (ST PMIC 0x25, DSP stream on
  v47, display, RS-MMC) are task H1's and T3.4b's.

## D43. Installed apps run in place from flash; not in v1 (S9.2)

*Owner, 2026-12-06: "Can we also research a loader that will work with the filesystem directly so
that there is no delay and it doesn't use up RAM?"; measured in [S9.2](spikes/S9.2-xip-apps.md):*
- Code can't run from files on `/data` or the card. An app is **installed once** into a reserved
  flash area (relocated for its address while copying) and then runs in place: it opens within
  1 ms of a built-in app and its code takes no RAM (only its variables, rounded to 4 KB). Install
  takes about 1.3 s (EL71) or 5 s (S75) for a 546 KB app, under 0.1 s for small ones (estimates).
  NXFLAT and position-independent ELF don't work on our NuttX for FW89's apps.
- **Decision: not in v1** (T7.3 stays after v1). If T7.3 goes ahead it uses this design instead of
  D40's "install apps into `/data`", with direct calls in ARM code, imports through the D16 table, a
  blank-check format of the area, and `platform/sd` bouncing DMA for non-identity buffers. The
  prototype stays on branch `fw89-xipapps`.
- **Owner, 2026-12-06: reserve the area now, 8 MiB on both phones** ("Let's make that partition
  8Mb on S75 too"), taken from `/data`, so installing apps later needs no move of users' `/data`
  (task T7.3a). The owner wants users to be able to change its size some day, but **resizing is
  not designed now** ("let's not get more into resizing for now"): T7.3a only reserves the area.

*Update, 2026-12-07 (T7.3a):* the apps region is A1000000–A17FFFFF (8 MiB) on both phones, right
below `/data` (now from A1800000; EL71 157 blocks, S75 317), image-header id 0x15, flash map version 2.
boardgen and fw89img keep it within 32 MiB of the fw region (direct ARM calls into the firmware).
It stays erased: build-flash erases it, `platform/flashmap` refuses writes to it, and region files
(T7.4) list it as "leave erased" with no file. On a phone flashed from stock without this area it
keeps old bytes until T7.3 blank-checks and erases it on first use. The S75 map now uses all 10
entries the image header allows: a new S75 region needs a header format change.

## D44. MMC and RS-MMC cards (T3.4b; amends D32)

*Coordinator, 2026-12-06, from T3.4b's report and `doc/hw/mmci.md` facts 21–27:*
- MMC, RS-MMC and MMCmobile cards (byte and sector addressing) are supported in v1 with the
  stock's values: OCR 2.8–3.0 V, RCA 1 assigned by the phone, 200 kHz set-up, data clock up to
  12 MHz, 1-bit bus, no CMD6. Tested on QEMU's unmodified eMMC model (attached by hand, see
  `doc/emu-gaps/2026-12-06-no-mmc-card.md`) and host tests against a scripted card.
- FW89's four differences from the stock (CMD8 first, CMD1 with the sector-mode bit, one EXT_CSD
  read on cards over 2 GB, a 10 ms poll for up to 1 s, multi-block transfers) are reads or
  arguments a card ignores: risk class "none" under D38.

## D45. powerd owns the backlight, alerts and start modes (T4.3)

*Coordinator, 2026-12-06, from T4.3's report (`doc/powerd.md`, `doc/hw/battery.md` facts 13–23):*
- powerd owns the backlight; the UI reports keys as activity. On a dark screen the first press
  only lights it, except volume, play/pause and END. At the timeout the backlight dims to level
  1, then goes off 5 s later; the panel is not put to sleep (FW89's panel sleep isn't the stock's
  sequence yet).
- The gauge follows the stock's method: the board's idle curve and default cut-off live in the
  board file's `[battery]` table; the shown level maps capacity as the stock does. Low alert at
  ≤10 % (again only after rising above 10 %); the stock's level 0 (≤ 5 %) also raises the low
  message, never the empty one.
- The curve is applied to an estimated unloaded voltage (battery.md facts 24, 37–39: an old
  battery's sag under load read as 69 → 16 % in 150 s). The first reading is the anchor; the drop
  over the first 2 minutes and after each settled screen/playback change is learned as an offset
  per load state. The voltage is smoothed over about 2 minutes and the shown level falls at most
  1 point a minute. FW89 measures no current, so the level may read a little high, and an
  unrecognised load still counts as discharge.
- Empty is by voltage only, never by level (owner, 2026-12-11; battery.md facts 20–21, 25–27).
  It is, held for 30 s, the reading without load at the idle cut-off, or the estimated rested
  voltage at the idle cut-off once the level has come down to 0; or, held for 10 s, the reading
  at any load at the floor, the lowest loaded cut-off the stock adapts to (EL71 3210, S75 3190,
  S68 3180 mV; board key `cutoff_floor_mv`). The stock's loaded cut-off is not used alone: FW89's
  load drops the reading 150–500 mV below the rested voltage, and the stock compares a slow,
  slew-limited average with it (facts 37–38). The floor switches off from any level against deep
  discharge or a brown-out when the estimate is wrong. FW89 chose both hold times; the owner
  accepted these rules on 2026-12-13. Whether the floor leaves enough margin for flash writes on
  an aged cell still needs hardware validation.
- Once empty, it stays empty until the charger changes or a faked value restarts the gauge (the
  stock clears its empty state when charging starts). The empty alert has a 10 s countdown;
  powerd switches off by itself 15 s after it, waiting 1 s for the shutdown screen. When powerd's
  empty alert clears, the UI stops its countdown (the stock sends "empty off").
- Charge-only start: the DSP, audiod, mediad and telephony start on a separate thread once END is
  held; the debug console stays usable; removing the charger switches off.
- Defaults: brightness 5 (D26), backlight 30 s, keypad lock 60 s. *Amended 2026-12-10 (owner):*
  the automatic keypad lock is off by default (never), and when it is set it locks only on the
  idle screen; in an app or under a dialog the timeout passes without locking.
- A DSP command wakes the DSP, and power-down is refused while it's in use.
- Debug-only fakes of the voltage and charger stand in for what the emulator can't model
  (`doc/emu-gaps/2026-12-06-pmic-d1094xx.md`, `...-battery-adc-fixed.md`); `ui-status batt=`
  stays a test override.
- Open: no backlight fade (stock: one step per 27.7 ms), no keypad-light control, the loaded
  curve and battery-type detection unused, idle CPU load unmeasured.

## D46. S75 W2182: boost gate, write allow-list, RAM-boot probes (T3.2c)

*Coordinator, 2026-12-07, from T3.2c's report (`doc/hw/w2182.md` facts 1–17):*
- On the S75 the backlight boost may start only after `hal_w2182_gpio_safe()` returned 0 (GPIO3,
  the flash LED's enable, read back as an output driven low), in RAM and flash builds. Otherwise the
  display stays off and the W2182 is powered down.
- RAM boot writes only W2182 register values traced from the stock, like the PMIC allow-list
  (today the eight GPIO-block values).
- Single-purpose RAM-boot HAL-test payloads (`os/bare/build.sh --ram <board> haltest <suite>`) are
  the format for hardware probes; only suites on build.sh's `ram_suites` list may be built so.

## D47. Time follows the STM; RAM-boot sessions end without a battery pull (H1)

*Coordinator, 2026-12-07, from H1's report (`doc/hw/timers.md` facts 6–11,
`doc/hw/s75-hardware-run-1.md`, `doc/hw/el71-hardware-run-1.md`):*
- On the owner's EL71 FW89's clock ran 3.98× fast against the RTC: the NuttX tick assumed GPTU0
  counts the 26 MHz FPI2 after the 104 MHz switch. The tick never assumes a peripheral clock again:
  GPTU0's rate is measured against the STM (stock STM_CLC, 1 MHz) at start and system time follows
  the STM, any number of ticks per interrupt. Hardware delays (`hal_udelay`, the PMIC watchdog)
  were already on the STM. Which of the two explanations is true (GPTU at 104 MHz, or a 16-bit
  reload) is open; the `tick:` lines of the next hardware run decide it.
- Every RAM-boot payload can end without a battery pull: the bare payload stops serving PM_WADOG
  after 20 heartbeats; full FW89 ends with `fw89 poweroff` or END held (EL71: the stock POWER =
  0x14; S75: POWER isn't on the allow-list, so the watchdog loop ends it as on the stock S75).
- EL71 RAM boot puts GPIO 63/112/17 (flash LED and slider LED switches) at the stock rest state
  before the boost; S75 RAM boot keeps the W2182 unpowered until its set-up is known (D46, T3.2c).
- The EL71 kit's cable is a PL2303 at 1625000 baud; the S75's an FT232R up to 921600 (D42).

## D48. Debug commands on their own stack; stack checks in debug builds (T4.4b)

*Coordinator, 2026-12-07, from T4.4b's report:*
- Debug commands run on their own 32 KiB thread. Debug builds (RAM-boot debug included) colour
  stacks and assert on a 256-byte margin hit at every context switch and IRQ; a command that used
  more than 3/4 of its stack prints `fw89: stack high ...`.
- `fw89_surface_new` joins the SDK table without a version bump: the header declared it since 0.1
  and v1 doesn't use the table. `gen_api_table.py` now fails on any SDK declaration it can't place.
- NuttX patch 0004: FAT looks up full-length 8.3 names (12 characters) as short names (D28).

*Update to D46, 2026-12-07 (T3.2c part 2, `doc/hw/w2182.md` facts 18–25):* the gate is in for RAM
and flash builds: `hal_dif_init()` runs `hal_w2182_hold_flash_off()` first; the boost values
(LIGHT_CONTROL 0x3E, LIGHT_ENABLE 0x05) are accepted only while the hold-off is confirmed. Without
it, RAM boot has no display (`ui -19`) and flash builds draw through the DIF with the backlight
refused (`hal_light_display()` writes only the PWM level and returns -EPERM). GPIO 87 stays low while
the flash LED is held off, as in the stock. The probe reads exactly the stock's 38 set-up reads.
Open, needing an owner decision or a W2182 emulator model: the W2182 clock trim (register 0x88
against counts in 0x94/0xA0) can't be derived statically; before FW89 writes registers 0x408–0x418
it must read GPIO3's pin function back again.

## D49. Idle screen, menu and wallpaper (T6.1)

*Coordinator, 2026-12-07, from T6.1's report:*
- The idle screen and the main menu stay system screens in ui/appmgr, not apps. The menu's live
  status lines are chosen by app id (music: the queued song; files: the card's free space).
- Release builds list Music, Files, Settings in that order; debug builds put the debug apps first
  (the walks expect them there).
- A user wallpaper is fitted once (centre-crop) and kept as RGB565 in `/data/settings/wallpaper`;
  SDK 0.3 adds `fw89_wallpaper_set`. PNGs are limited to 800×800 (decoding can take about 5 MiB).
- Navigation the user starts (idle screen, menu, switcher) clears the app's return links, as the
  mockup does. The clock applies the time-zone setting; the RTC stays in UTC.
- Open: the EL71 slider lock (the slider can't move in the emulator; its polarity is unknown,
  D27), the headset button (no SDK role yet).

## D50. Settings and About (T6.3)

*Coordinator, 2026-12-07, from T6.3's report:*
- Settings is an app (`apps/settings`); About is its own app (`apps/about`), opened from Settings'
  last row. Licences come from THIRD_PARTY.md through `tools/licenses`; the build fails when a
  vendored component has no licence file; NuttX notices are filtered to the build's configuration
  and shown in ~8 KB pages (a 64 KB label crashed LVGL's `lv_text_ap_proc`).
- SDK 0.4 (on T6.1's 0.3): every phone setting through `fw89_sys_get/_set`, `fw89_sys_reset`,
  `fw89_time_set`, device info. `POWERD_VALUE_DEFAULT` (INT32_MIN) means "back to default";
  `MEDIAD_REQ_LEGACY` carries the legacy tag encoding.
- Defaults: key clicks off; key tones level 8 at 2.5 dB per step; lock on close on (stored only
  until the EL71 slider can be tested).
- "Reset settings" resets phone settings and the wallpaper; files, the music library, apps' own
  settings and the time are kept.
- Owner, 2026-12-07: About is not in the main menu; it is reached only from Settings' last row (a
  "hidden from menu" flag in the app definition, T6.2). The boot image (`assets/images/boot`, the
  Viktor89 snowflake) is CC0-1.0 ("the freest licence possible") and About lists it.
- Owner, 2026-12-16. On phones with telephony, Developer sits immediately before Settings in the main
  menu and opens a submenu containing Cell monitor. Up from the first row still selects
  Settings. The console command stays available.

## D51. Files app (T6.2)

*Coordinator, 2026-12-07, from T6.2's report:*
- Files (`apps/files`) shows two drives, Phone (`/data`) and Memory card; paths read "Memory
  card/Music"; `/data`'s system folders (apps, cache, settings) are hidden at its root. Copy, move
  and delete run on their own thread behind a progress dialog with Cancel; a failed or cancelled
  copy leaves nothing behind; errors name the cause (card removed, full, read-only, name too long,
  I/O). A move whose source can't be deleted keeps the copy and reports the error.
- "Same name" ignores case and accents. FAT dates on the card are stored as UTC
  (`CONFIG_FS_FATTIME`).
- SDK 0.5: `fw89_format_size`, `fw89_collate`, `fw89_same_name`, `fw89_list_path`, and
  `menu_hidden` in `struct fw89_app_def` (About uses it, D50).
- Debug builds have a pause-file hook (`/data/apps/files.pause`) that holds a copy for the tests.

## D52. Boot, shutdown, charging and low-battery screens (T6.4)

*Coordinator, 2026-12-07, from T6.4's report:*
- The boot, shutdown and charging screens stay system screens in `ui/chrome/layer.c` (not
  `apps/charge/` as the brief said): they must exist before and after any app runs.
- Start order: powerd, then the UI (boot screen), then the DSP, audiod and mediad, then
  `ui_started()` closes the boot screen (at least 1.5 s). `fw89_main: ui N` still means "start
  complete". Alerts raised while the boot screen is up are held and shown when it closes.
- Shutdown steps are shown in their real order: "Stopping audio" (only when something is playing
  or paused; the UI stops audiod itself) then "Saving files". The mockup's order is superseded.
- "Battery low" repeats every 5 minutes while the level stays at or below 10 % without a charger
  (FW89's choice, not a stock fact); D45's immediate alert still needs a rise above 10 % first.
- The charging screen's level pulses (`chargePulseMs`, 2.4 s) and pauses while the backlight is off.
- Not yet verified: a real charger, charger events and a real discharge (hardware only).

## D53. Hardware bring-up checklist (T7.4)

*Coordinator, 2026-12-07, from T7.4's report:*
- `doc/hardware-bringup.md` is the owner's procedure: RAM boot first (D38), one feature per step,
  stop conditions, every expected serial line cited by file:line; flashing FW89 is a separate,
  gated stage that needs the owner's explicit go.
- web-tools facts found while writing it: its built-in drivers include none for SGOLD2 (EL71 and
  S75 need a custom `.vkd`; it should mark BCORE as bootcore and EELITE/EEFULL as nowrite); blocks a
  file covers completely are written without a compare (D38 corrected); the flasher works through
  the boot ROM, so a broken FW89 in the firmware slot stays recoverable.
- web-tools hazard (reported to the owner, not FW89's code): `makeDumpFileName()` names dumps from
  0x1000000 up with three hex digits (`_From_100`), which `getAddrFromFileName()` rejects, so the
  flasher page reloads such a file at offset 0 — the bootcore. Fixed in sieflasher 295cea0 (four
  digits from 16 MiB on) and picked up by web-tools; older dumps named `_From_1xx` must be renamed
  to four digits (`_From_0100`) before loading them.
- Proposed, not started: a `fw89img regions` task (region files `<board>-<region>_From_<HHHH>.bin`,
  four hex digits, a manifest, refusal when a write range touches a kept region).
- Open: whether a backup of the owner's own EL71 exists (EL71v45 may not be from that phone); the
  bare payload's `SDRAM FAIL` loop never switches off (battery pull on the EL71).

## D54. Removed (2026-12-14): superseded by D67/D68 (sieffs on /data keeps the EL71's program regions, [hw/nor-flash.md](hw/nor-flash.md) fact 16); the Spansion command set is supported since D38's AMD amendment. History: [spikes/S-lfs-block-size.md](spikes/S-lfs-block-size.md).

## D55. FLAC on the DSP (T5.1d)

*Coordinator, 2026-12-07, from T5.1d's report:*
- `dsp/flac` decodes FLAC (up to 16 bits) on the TeakLite, bit-exact with dr_flac on every
  fixture; audiod registers `flac-dsp` above dr_flac and falls back to it (`audio.dsp_decoders`).
  EL71 only: the S75 keeps dr_flac until dsp facts 19/20 are checked on it.
- Budget: 897 of 1378 free P-RAM words (481 left), D:0080–3A7F, shared RAM 0x380–0x57F per slice;
  commands 53/54 on pipe 0, the DSP signals on line 2. 6.5 % of the DSP for CD stereo, 10 % worst.
  *Amended 2026-12-11 (coordinator, from b088f76, b978f6d, c25dc49): with GSM layer 1 on the same
  DSP since D66, FLAC uses D:0A00–2A5F (frames streamed through a window at D:1C00–2A5F) and
  shared RAM 0x380–0x55F, its commands go on pipe 1 (one owner per pipe), and it refuses frames
  while a traffic channel claims its XRAM (`dsp_xram_claim()`); dr_flac decodes those.
  [audiod-decoders.md](audiod-decoders.md) and [hw/dsp-memory-map.md](hw/dsp-memory-map.md) fact 26
  have the details.*
- A DSP command blocks the stock PCM interrupt (dsp-boot fact 16): slices are 128 samples
  (0.21 ms per command); 384 broke the stock player's output. Tune on an EL71 (S0.3 suggested ~64
  for a voice-call margin).
- Emulator only so far: ARM instructions per second of audio −71 % (qemu-arm count), ARM busy time
  −23…−32 %, but wall time per decode is higher because of ~3600 commands per 5 s. Hardware
  measurement comes before the next DSP decoder (MP3 synthesis, proposed as T5.1e).
- dspasm refuses r6/r7 as address registers; decoded PCM returns to the ARM.

*Amended 2026-12-16.* At the owner's request the [MP3 window](mp3-dsp.md)
runs on the DSP starting with EL71 emulator validation. Hardware timing is still pending.
The ARM retains DCT history so a failed or interrupted command can fall back without
replaying compressed data. The two codecs serialize their use of XRAM and the completion IRQ.
MP3 chains short commands through that IRQ to reduce decoder thread wakeups. The
paired-load kernel returns to the stock dispatcher after every two slots, keeping the
stock PCM graph responsive ([measurements](spikes/mp3-window.md)).

*Amended 2026-12-12 (accepted by the owner the same day):* the packet channel writes FLAC's
shared staging words, so layer 1 claims them (`dsp_staging_claim()`) from before it writes them
until the DSP has taken them, and FLAC leaves those frames to dr_flac
([hw/dsp-memory-map.md](hw/dsp-memory-map.md) fact 28). Slices are now **64 samples**, not 128:
back-to-back 128-sample commands at a track's start made the stock player replay half of its
1 ms output ring (23 replays in 24 plays; 0 in 96 with 64). The DSP path takes about 40 % more
time for the same audio; 32 kHz stereo still decodes about 8x faster than real time
([audiod-decoders.md](audiod-decoders.md), [hw/dsp-boot.md](hw/dsp-boot.md) fact 16).

*Amended 2026-12-16.* FLAC sends up to eight 64-sample commands per decoder thread wakeup.
The completion interrupt chains them only while the input window and shared PCM buffer
have room. This preserves the headset timing limit on each command and roughly halves
[elapsed decode time](audiod-decoders.md#flac-on-the-dsp) on two EL71 emulator clips.

*Amended 2026-12-16.* AAC long IMDCT pre-rotation uses the
same completion interrupt and codec lock. Each slice carries its own twiddles
to avoid persistent XRAM ownership. The original spectrum stays on the ARM
until all required commands succeed (at most seven for 512 nonzero pairs).
*Removed 2026-12-18 (owner, 2026-12-17, the review's arch 5):* the AAC transforms (commands 56
and 58, `aac-dsp`/`m4a-dsp` on PacketVideo, `dsp/aac`) were never automatic after 2634c10b and are
deleted; AAC-LC moved to DSP jobs as MP3 did (D122).

*Amended 2026-12-16.* For video the default uses the [DSP interpolation
filter](video-audio-dsp.md) where the output rate is two to six times the input.
The AAC and MP3 partial transforms still cost ARM time in video, so feeds leave
them on the ARM unless selected explicitly. Files keep their DSP decoders.
The debug key `audio.dsp_decoders = 2` also selects the transforms for feeds.
*(Since D108 and D122 both transforms are gone: MP3 and AAC-LC run as DSP jobs in files and
feeds alike, and `audio.dsp_decoders = 2` only adds flac-dsp for FLAC video soundtracks.)*

## D56. Parallel check.sh (T0.5)

*Coordinator, 2026-12-07, from T0.5's report:*
- check.sh runs the emulator tests as parallel jobs, longest first (`build/check-times.txt`);
  `CHECK_JOBS` sets the limit, default 8 because other agents share the 32-core machine; 12 on a
  quiet machine brings the emu tier down to its longest test (~6 min). `CHECK_JOBS=1` is the old
  serial behaviour. Shared inputs are built once in a preparation step; while jobs run
  (`FW89_CHECK_PARALLEL=1`) the build and flash tools refuse to write shared outputs.
  *Amended 2026-12-10 (owner):* the default is half the cores (16 on this machine), for faster
  iterations; `CHECK_TESTS` and `CHECK_BOARDS` run a subset of the emulator tests and boards.
- Adding a test is one `emu_test [--alone] NAME BOARDS PATTERN SCRIPT ARGS` line (BRIEF.md,
  AGENTS.md). Only `nuttx-nsh` runs alone: its uptime check compares with the host clock.
- Measured with 48 tests: 10–11 min wall at 8 jobs (emu 8:45), 62.5 min at 1 job; values match
  the serial run except load-independent noise and PM_WADOG's longest interval (one tick later
  under load, inside its window).

## D57. Browser, TUN port and the network configuration (browser)

*Task agent, 2026-12-08, from the browser task's report ([browser.md](browser.md)):*
- The network stack is a Kconfig fragment of its own, `common/net.defconfig`, included by the
  four `fw89*` defconfig fragments; `nsh` and `bare` stay as they were. It selects
  `CONFIG_ALLOW_BSD_COMPONENTS` only for NuttX's TUN driver (BSD-3-Clause, listed in
  THIRD_PARTY.md) and `CONFIG_NETDEV_LATEINIT` (no Ethernet to start).
- The modem app's TUN goes over NuttX's `/dev/net/tun` and the socket ioctls
  (`third_party/osmocom/port/nuttx/osmo_tun.c`), replacing the stubs in `osmo_port.c`; the
  default route of a PDP context points at the interface's own address, as osmocom-bb's APN FSM
  expects a gateway.
- The browser is `apps/browser` on the SDK and POSIX only, with an HTTP client of its own
  (`fetch.c`): NuttX-Apps' `webclient` is not an allowed include for `apps/` (the layering),
  and moving it into `services/` for one user would be the larger change. HTTPS was out at first
  (no TLS stack; D59 brought it); pages are plain text with numbered links.
- SDK 0.6: `command` at the end of `struct fw89_app_def`, an app's own debug console command
  ("fw89 browser fetch URL"), which the UI dispatches on its thread. It is how the tests start
  a download deterministically, and a general hook for any app.
- A test HTTP server (`fw89 httpd`) lives in `services/init` (debug builds): one built-in page on
  the loopback address, so the browser's host walk and emulator test need no network; the same
  code runs on the host. `fw89 net status` lists `/proc/net`.
- The GPRS end-to-end test (`https://example.com/` through the emulator's slirp) is in
  `test/emu/browser_test.py --gprs` and exits 77 until the TUN has an address; check.sh runs the
  loopback part.

## D58. Removed (2026-12-14): the signalling-command packet channel was replaced on 2026-12-11 by the DSP's own packet mode, as the stock runs it ([hw/gsm-l1-dsp.md](hw/gsm-l1-dsp.md) "The packet mode", facts 38–43); layer 1 is SieGSM's since D90 (`platform/gsm-l1/l1_pdch.c` there).

## D59. HTTPS: Mbed TLS, the Mozilla roots and the SDK's TLS client (browser)

*Task agent, 2026-12-08, from the HTTPS task's report ([browser.md](browser.md)):*
- The TLS library is Mbed TLS 3.6.8 (Apache-2.0, dual-licensed; FW89 takes the Apache-2.0), a
  submodule at `third_party/mbedtls` on the 3.6 LTS line, built from `third_party/tls` with
  FW89's own configuration (a copy of `mbedtls_config.h` would drag in the defaults). Not
  NuttX-Apps' mbedTLS: it brings the library's whole configuration and its sockets, and FW89
  wants a client the browser's socket feeds and nothing linked that an image doesn't use. The
  configuration is a TLS 1.2/1.3 client (ECDHE with X25519/P-256/P-384, ECDSA, RSA PKCS#1
  v1.5 and PSS, AES-GCM, X.509, SNI) with TLS 1.0/1.1, CBC and session resumption out.
- The root certificates are Mozilla's, as curl's `cacert.pem` distributes them (MPL-2.0):
  `assets/tls/cacert.pem` with `PROVENANCE` (source, date, SHA-256), compiled in as DER arrays
  by `tools/tls/gen_roots.py` (113 certificates, 120 KiB). Compiled in rather than a file on
  /data: the browser's verification must not depend on a store an app writes; a trust store
  with the UI to match is a later decision. The bundle is refreshed by hand, with the
  provenance, when Mozilla's changes materially.
- The client is the SDK's (`fw89_tls_*`, `sdk/src/tls.c`, SDK 0.7), not a library under
  `apps/` or `services/`: the layering lets an app see only `sdk/include/fw89`, and TLS is
  something every app that opens a socket may need. There is no TLS thread: the app's thread
  runs the handshake between its socket waits (`fw89_tls_open` says `-EAGAIN`), so Cancel and
  the browser's 20 s limit keep working. Two layers were widened for it: `sdk/src` may include
  `platform/include/` (the RTC's state) and `third_party/mbedtls/include/`, and `services/init`
  may include `sdk/include/fw89/` (the debug image's TLS test server shares the client's
  random source and the test CA's trust).
- Certificates are verified for real and nothing is skipped silently: an unknown or self-signed
  issuer, a date outside the certificate's validity, another host, a server that speaks only
  TLS 1.0/1.1, a handshake that fails: each ends the fetch with its reason, and there is no
  "continue anyway". The root bundle is in memory; `fw89_tls_trust()` adds a root until the
  next start, which only the debug image's test server uses.
- The clock: the dates are checked against the RTC, and a phone whose RTC was never set or
  lost its time runs from the default date ([rtc.md](hw/rtc.md): 2026-12-06), so `rtc_state()` is asked as
  well as the date: a clock that isn't set (or is before 2020) is refused with "clock not set"
  rather than trusted by luck. An automatic time source is open ([browser.md](browser.md)).
- Random numbers: NuttX's entropy pool (`CONFIG_CRYPTO_RANDOM_POOL`) as `/dev/urandom`, with
  a seed the board adds at start (the system timer around the RTC and the ADC's conversions,
  `board_init_rngseed`), feeds one CTR_DRBG for the TLS sessions and PSA. There is no
  hardware RNG that FW89 knows of on the PMB887x; the pool's entropy is thin on a quiet phone
  after a cold start, which the report says for the owner. No random source at all (a
  configuration without the pool) fails the handshake with `-ENOENT`, never with fixed keys.
- The debug image's test server speaks TLS too (`fw89 httpd start --tls`): a test CA and a
  server certificate for localhost and 127.0.0.1, with their private keys in the repository
  (`test/fixtures/tls/phone`, made by `test/fixtures/tls/gen.py --embedded`): test material,
  named "FW89 test", trusted by that image's TLS client alone, and not in release images
  (the stubs there, and the linker drops Mbed TLS's server side and the key). With it the
  browser's `https://` to the phone itself is tested on the host and in the emulator without a
  network.
- The costs: both boards' debug images grew by 312 KiB (the library at -Og, the 120 KiB of
  roots, the test server) and their release images by 279 KiB (the EL71 debug image: 3628496 to
  3947592 bytes, 25.1 % of the fw region; the S75 release image: 1744296 to 2029760, 12.9 %);
  the fetch thread's stack by 8 KiB. A TLS session's heap is about 40 KiB while a page loads.
## D60. The multi-tap editor's keys are the stock's (browser)

*Task agent, 2026-12-08, from the keyboard task's report (doc/ui/README.md, "Multi-tap
editor"):*
- The editor's cycles are the EL71 firmware's own tables (facts with their addresses in the UI
  README): key 0 is the punctuation key `.,?!'"0+-()@/:_`, key 1 is space then `1`, and 2–9
  carry their accented letters after the digit; the Cyrillic table is the stock's too, with the
  Latin letters after the digit. FW89's own additions are the upper case of the Cyrillic table
  (the stock has none) and the two-even-rows candidate strip.
- `#` is the letter case and a held `#` is `123`; `*` is the symbol sheet and a held `*` is the
  other alphabet. The stock's key handler for these was not established (its editor acts on
  its own key ids, not the key codes), so this follows the owner's request: short `#` never
  reaches `123`, and the language switch left `#`.
- The symbol sheet has the stock's special characters minus its currencies and Greek letters,
  plus `« » №`, in rows of seven with an address's characters first; the stock's dialog for
  them was not found, so the order is FW89's. A FAT name's sheet leaves out what FAT forbids,
  as the 0 key's cycle does.

## D61. J2ME: phoneME's CLDC VM with FW89's own MIDP 2.0 is in every image, which is therefore GPL-2.0 as a whole

*Task agent, 2026-12-08 to 2026-12-10, from the J2ME task's reports; D16 asked for phoneME.
The owner's decisions of 2026-12-09 and 2026-12-10 are below. What runs and what does not is in
[java.md](java.md).*

- **What it is:** phoneME's CLDC HotSpot VM 1.1 (`third_party/phoneme`, GPL-2.0-only, built by
  `tools/java/build_phoneme.py` through its javacall port, as an interpreter: without the VM's
  dynamic compiler) with the ROMized CLDC 1.1 class library, and **FW89's own MIDP 2.0** written
  in Java for it (`services/java/midp/src`: LCDUI, the game package, RMS, the MIDlet launcher),
  whose natives are in `services/java/src/midp.c`. A MIDlet suite is a jar with a `.jad` under
  `/data/java`; the Java app and `fw89 j2me run JAR` start it.
- **The facts:** phoneME is GPL-2.0-only (no "or later", no Classpath exception; Sun's Assembly
  Exception covers only Sun's own modules), so an image with the VM is a GPL-2.0 work.
- **The owner's decision (2026-12-09): "for now just ship it in the image."** An image that
  contains the VM is GPL-2.0 as a whole and ships as that; it is not held back for its
  licence. This is said wherever the image's licence is: in About > Licenses (the entry of
  FW89 names it), in [THIRD_PARTY.md](../THIRD_PARTY.md) and in
  [java.md](java.md). It is the one exception to D6's rule that GPL-2.0-only code is never
  linked with NuttX.
- **The owner's decision (2026-12-10): "every build should include phoneme."** The VM is in
  every image, with no opt-out (D66). JDK 8 and the 32-bit host compilers are therefore what every build needs
  ([development.md](development.md), "Java (in every image)").
- **What it does not change:** FW89's own code stays MIT ([LICENSE](../LICENSE)). Open is
  what a later move of all of FW89 to the GPL would change.

## D62. The built-in cell's GPRS quirks are handled in FW89's stack (GPRS on the emulator)

*Owner, 2026-12-10: the browser is to load pages over GPRS on the web emulator (emu.siepatch.dev,
the built-in cell of pmb887x-emu), and "BTS quirks are fixed firmware-side". This relaxes D13 for
the built-in cell: its quirks are handled where the handling is harmless on a live network, and
each one is written down with the fact it answers.*

- **Uplink LLC frames of at most 251 bytes** (`2026-12-06-builtin-cell-large-llc-frames.md`, since [fixed upstream](emu-gaps/README.md#fixed-upstream)):
  the SNDCP's N201-U is capped at 240 when a PDP context's TUN comes up
  (`third_party/osmocom/port/nuttx/l23_pdp.c`), so that longer packets are segmented. Live
  networks' N201-U is at least 270: the cap only adds segmentation there.
- **An access burst in the SDCCH/4's uplink frames is dropped** (T3 0–13 and 37–50 of
  timeslot 0, combined channel or not; `l1_rach_frame_ok()` in `platform/gsm-l1/l1_camp.c`):
  the channel request waits for T3 14–36.
- **The TFI of an uplink control message is read two bits early** by the cell (`rlcmac_handle_control`
  skips the page mode), which comes out right while the downlink TFI is below 8: the cell's TFI
  counter is left to wrap by itself; nothing is done.
- **A downlink TBF after a packet channel's release is assigned on the AGCH** (the cell's T3192
  bookkeeping differs from the stack's): the stack's radio state machine refuses it until the
  cell is "usable" again, so the search the modem app asks for after a release is answered with
  the cell's system information given again at once (`replay_bcch()`, `services/telephony/src/l1.c`).

*Why:* the web emulator is how the owner tests GPRS; the stock firmware shows the same cell
works with real stacks (the gap report), so these are the emulator's limits, not the phone's.

## D63. The traffic channel is the stock's: one TCH_26 command and the frame moved onto the timeslot (G4)

*Owner, 2026-12-09: calls are to work ("Both": GSM service and GPRS in one image).*

- **The DSP carries a TCH/F from one TCH_26 command** with the stock's parameters, and the TPU
  frame is moved onto the channel's timeslot with the stock's frame correction
  ([hw/gsm-l1-dsp.md](hw/gsm-l1-dsp.md) fact 34, [hw/gsm-l1.md](hw/gsm-l1.md) fact 23), so that
  the receive, the transmit and the monitor keep the positions they have on timeslot 0. The
  alternative, windows shifted by the timeslot (as the old signalling-command packet channel's
  were), would be new
  behaviour where the stock's is traced and simple.
- **Signalling first.** Layer 1 reports the channel to layer23 as L1CTL names it (chan_nr 0x08 | tn)
  and moves the FACCH and SACCH blocks; the speech frames stay in the DSP. A call is thereby
  assigned, alerting and released as far as the network's signalling goes. Speech is not built on
  the silent microphone model ([emu-gaps](emu-gaps/2026-12-06-microphone-input-silent.md)).
- **What is not the stock's is said so:** the stock rewrites a fill frame into the FACCH buffer
  every four frames and FW89 does not (the network decodes FW89's FACCH); the status words' bit 1
  is taken as the CRC flag by inference. Ciphering on the channel, EFR and AMR are open.
- **The test is the Osmocom network**, `test/emu/gsmnet_call.py`, alone in check.sh: the built-in
  cell takes no calls. Its MSC releases a call to its own subscriber at once, so the test shows a
  channel established and released within seconds, not a connected call.

*Why:* layer 1 follows the stock where the stock is traced; a call's radio channel is the part
every later feature (speech, handover, ciphering) stands on.

## D64. One image with GSM service and GPRS: the mobile app with the modem app's GPRS stack in it

*Owner, 2026-12-10, on being shown the two separate images (mobile: the number, calls; modem:
GPRS): "Both".*

- **The telephony app ("both", every image's since D66)** is OsmocomBB's `mobile` app (MM, CC: the registration with the
  SIM's number, calls) with the GPRS stack of its `modem` app (RLC/MAC, LLC, SNDCP, GMM, SM and
  the GPRS radio resource FSM of `src/modem`) running in the same process, on the same layer 1
  and under the mobile app's cell selection. The two other ways were weighed: MM and CC into
  the modem app means its own cell selection and RR too (`gsm322.c`, `gsm48_rr.c`: the largest
  part of the mobile app, and the modem app has no cell search of its own); two processes in one
  image would both own the layer 1 and both reset it.
- **Upstream's code is used as it is**; what joins the two is FW89's own
  (`third_party/osmocom/port/nuttx/l23_gprs.c`) and one patch the build applies to copies
  (`patches/modem-gprs-in-mobile.patch`), in the way of the virtphy patch: the fetched tree is
  kept. The patch changes nothing for the modem app alone.
- **The circuit-switched side owns the cell and wins the channel:** the packet FSM gets the
  serving cell's blocks from in front of the mobile RR, each RACH confirmation goes to the side
  that asked, and the packet channel is released without the app's re-sync of the layer 1.
- **Accepted by** `test/emu/telephony.py --both` (check.sh's `gsm-gprs` row): one boot with the
  location update, the SIM's number, GPRS attach and PDP context, a page by address over GPRS,
  a call dialled to its dedicated channel and the page again.
- **Still missing**, in [development.md](development.md) "Telephony (in every image)": the
  assignment of a traffic channel in the both image (the built-in cell takes no calls to one; on
  the Osmocom network D63 shows it with the mobile image), the routing area update after a cell
  reselection, and a transfer cut by a dedicated channel.

- **Owner amendment, 2026-12-13.** Release the Osmocom VTY tables after reading the
  configuration. FW89 has no live VTY. Future live commands or a configuration reload
  would require rebuilding or retaining the tables. See [the heap measurements](video.md#the-vtys-tables).

## D65. The CPU runs at 208 MHz on both phones

*Owner, 2026-12-10: "Let's set the CPU to 208 MHz, the hardware supports it."*

- **`hal_boot_early()` ends at 208 MHz:** after the flash timings and SDRAM, the EBU moves from
  the AHB to the PLL's 104 MHz (SDRAM in self-refresh around the SCU_EBUCLC2 handshake), then
  the AHB and the CPU to phase shifter 2 (208 MHz). This is the stock EL71's mode and the bsp
  flasher89's, validated on hardware ([hw/clocks.md](hw/clocks.md) facts 8 and 9). fSYS, FPI1
  and AHB_PER stay at PLL / 2 (52 MHz), the EBU at 104 MHz, FPI2 and the STM as they were, so
  no peripheral clock, baud rate or flash timing changes; time is the STM's (D47).
- **The S75 too:** its stock firmware never selects 208 MHz (clocks.md fact 10), but the owner
  says the hardware runs it; the first hardware run of an image with this change confirms it.
- The boot banners say `cpu=208`, and the HAL boot suite checks the new CGU values.
- **The user may cap it** (*owner, 2026-12-11: "Also let's make the max CPU frequency a setting a
  user can change"*): Settings > Processor offers 208 MHz (the default, as above) or 104 MHz, the
  stock S68/S75's running clock (clocks.md fact 22), kept as `cpu_max_mhz` in the UI's
  "system" namespace (`FW89_SYS_CPU_MAX_MHZ`, SDK 0.19) and applied when the UI starts;
  `fw89 cpu max [208|104|52]` sets it until the next start.
- **Amended 2026-12-11 (owner's plan): 104 MHz the stock's way, and 52 MHz in Settings.** The
  first cap was CGU_CON2's CPU divider on the 208 MHz AHB. Now `hal_clock_run()` makes the stock
  EL71's switch from 208 to 104 MHz, step for step: the AHB on the PLL, the EBU on the AHB at
  104 MHz, PHASE2 powered down (clocks.md fact 23). The end state is the stock S75's and S68's
  running state (CGU_CON1 0x00220002, CGU_OSC 0x00030101; CON2 differs only in CLK48M, which
  USB needs). 52 MHz is the EL71's own 52 MHz state, the CPU divider / 2 on that 104 MHz AHB
  (fact 25), and is the third choice in Settings > Processor (208, 104, 52; SDK 0.21). Going
  back to 208 MHz is the stock's switch up (fact 24). fSYS, FPI1, AHB_PER, FPI2 and CON3 never
  change, so baud rates, the MMC and SIM clocks, the STM and the tick keep their rates. The
  idle switch returns to the capped state. Verified in the emulator on all three boards
  (clocks.md "The running clock's cap"): the CGU registers equal the stock S75's, the HAL clock
  suite, 8 boots at once at each cap with no SIM reset, `telephony.py --both` at 104. At 52 MHz
  GPRS after a call fails in the emulator on all three boards (GPRS before the call works,
  twice as slow), not investigated further.
- **Amended 2026-12-11 (owner: "yes lift the cap for radio/data too"; "change the name 52 MHz to
  52 MHz (best effort)"):** a dedicated or packet channel lifts a 52 MHz cap to 104 for as long as
  it is open (`CPU_CLIENT_RADIO`, held by layer 1 as `CPU_CLIENT_SIM` is by the SIM driver); the
  scan and the camp stay at the cap. Settings names the choice "52 MHz (best effort)". The
  emulator's failure of GPRS after a call at 52 may be the known gap of a clock change during a
  call ([emu-gaps/2026-12-10-cpu-clock-change-time.md](emu-gaps/2026-12-10-cpu-clock-change-time.md)),
  which the lift's own switch can also meet; the phone decides.

## D66. One image per screen size and build type, with every feature

*Owner, 2026-12-10: "Let's get rid of builds without telephony/gsm etc. All the builds we're
testing should contain all the features. There are too many different builds now", and "RAM
payload should build with the stack if possible".* First written as one image per board;
since [D84](#d84-one-image-per-screen-size-the-phone-is-detected-at-start) one image serves
every phone of a screen size, and `<board>` below stands for the image's name.

- **Every image of FW89's userland has the Java VM and the telephony stack:** release and debug
  flash images and the RAM-boot payloads. `tools/fw89.py` has no `--telephony` and no
  `--no-java` any more; an image is `build/<board>` or `build/<board>-debug` (RAM payloads
  `build/<board>-ram[-debug]`). Such an image is AGPL-3.0 as a whole (D30) and carries GPL-2.0
  phoneME (D61).
- **The telephony app is "both" (D64) alone:** the firmware builds no `mobile`-only or
  `modem`-only app; their code paths in `services/telephony` and the port (the modem app's
  fixed channel, its GMM-based status, `l23_call_none.c`) are removed. The host build of
  layer23 (`tools/telephony/hostnet`) keeps Osmocom's own `mobile` and `modem` programs.
- The standard RAM payload uses music already on the phone or card. Only flash packaging
  adds the bundled tracks to the data image by default.
- **The RAM payload fits:** 5.79 MB with the stack (EL71 debug), its image and .bss end at
  0xA8613DA8, leaving about 9.9 MB of the 16 MiB SDRAM for the heap, against the stack's 1.4 MB
  after registration. Its flash writes stay within D38's limits (`check_flash_writes.py`). On a real phone
  a RAM-booted image with a SIM registers on the network like a flashed one.
- **What stays apart:** the bring-up configurations, NuttX's NSH image (`build/<board>-nsh`)
  and `os/bare`'s first light, and the HAL test images, which are test harnesses, not FW89.
- **Tests:** every emulator test runs on the debug image (the release one only for
  `fw89-release`). Every image registers on the emulator's built-in cell, so a screenshot is
  taken once the phone has registered (`test/emu/uidemo.py` `wait_registered`): the status bar
  then always shows the same signal. `test/emu/telephony.py` runs the registration, the PIN and
  the one-boot GSM and GPRS pass on both boards; check.sh's `gprs` and `gsm-gprs` rows are gone
  into its `telephony` row.

*Owner, 2026-12-10, on making the RAM-boot payload smaller: "Do 1,2,3. Keep CJK for the full
firmware, but not for the RAM boot. For wallpaper and boot keep one copy and tint."*

- **CJK only in flash images.** RAM-boot payloads leave out the kana, kanji and Hangul ranges
  (`flash_only = true` in `tools/fonts/fonts.toml`, `--ram-boot` of the font builders, passed for
  `FW89_RAMBOOT` builds). A payload holds its fonts in SDRAM beside the heap; a flash image reads
  them in place, so it keeps every range. This is a build-type difference, not a feature variant:
  every image still has every feature. The CJK fallback fonts stay with the arrows the UI's
  strings use; a CJK character in a file name or a tag draws as LVGL's missing glyph. About 1 MB
  of the EL71 debug payload ([ramboot.md](ramboot.md), the comparison table).
- **The licence texts are packed** (raw deflate, 240 KB to 65 KB): About unpacks the text it
  shows with the SDK's `fw89_inflate` (lodepng's inflate, already in the image for cover art).
- **One copy of the theme wallpaper:** the dark one is stored, and the light one is tinted from it
  at run time by an affine colour map that `tools/ui/gen_images.py` fits by least squares. Its
  pixels differ from the old light copy by at most 1 level of red, 4 of green and 2 of blue in
  RGB565 (mean 0.23 levels, mostly the dither); the faint rings are a little fainter. The
  tinted copy takes 150 KB of heap (EL71) while the light theme is shown. The boot image was
  left with two copies, for the owner to choose: the snowflake picture is the same in both
  themes, but it sits on a radial glow that is dark in one theme and flat white in the other,
  and its dark parts touch the dark background, so no colour map turns one copy into the other
  (the best affine fit is off by up to 55 levels in 99 % of the pixels).

*Owner, 2026-12-11, asked whether to store the snowflake once with an alpha channel and draw the
glow at run time: "Yes, store one copy of the snowflake".*

- **One copy of the snowflake, in every image** (flash and RAM boot): `tools/ui/gen_images.py`
  stores it at the board's `bootImage` size with the source's own alpha (the WebP is RGBA; Pillow
  scales it premultiplied, so no fringe of the transparent colour), as raw deflate of its RGB565
  plane then its A8 plane, transparent pixels zeroed. That was the smallest of the formats at
  hand: EL71 31.5 KB (ARGB8888 deflated 54.8 KB, RGBA PNG 54.4 KB, row-filtered RGB565A8 39.4 KB;
  LVGL's RLE and LZ4 are not built in), S75 and S68 12.6 KB, against two RGB565 copies of
  124 KB (EL71) or 38 KB. The snowflake has a colour photo in its middle, so A8 with one colour
  would not do.
- **The glow is drawn at run time:** `boot_image()` (`ui/chrome/layer.c`) inflates the snowflake
  with `fw89_inflate`, draws the theme's glow (the mockup's three stops, in integers with 8.8
  colours) and puts the snowflake over it into one RGB565 buffer in the heap; the light theme's glow is flat white.
  The old pictures had no dither, so neither has this. `boot_compose()` in `gen_images.py` is
  the same computation; the host renders match it pixel for pixel.
- **Against the old copies,** in RGB565 levels: every pixel within 1 level of red, green and
  blue. EL71 dark 4.20 % of the pixels differ (mean 0.017 levels over the box), light 2.95 %
  (0.012); S75/S68 dark 7.11 % (0.028), light 5.23 % (0.022). The differences are the
  snowflake's soft edge (its colour kept at RGB565) and, in the dark theme, some of the glow's
  pixels at a level boundary; opaque pixels and the light background are exact. The boot and
  shutdown goldens (host el71/s75, emulator el71/s75/s68) are updated after looking.
- **Cost:** the picture is made when the boot or shutdown screen is shown (again only if the
  theme changes meanwhile): EL71 about 20 ms to inflate and 40 ms to draw, S75 and S68 10 and
  20 ms, in the emulator clocked at 8 ns per ARM instruction (`--qemu-icount shift=3`, 10 ms
  clock steps; the console's `ui: boot image …` line gives the phone's own). The glow takes
  little of it: in RGB565 it changes at about a hundred radii, so one quadrant is filled from
  that list without square roots and mirrored; the square root and the mix are only for the
  snowflake's soft edge. Heap: the picture, 124,320 bytes (EL71) or 38,016 (S75, S68), while
  the screen is up, freed when it goes; while drawing, also the inflated snowflake (139,968 or
  43,200 bytes), lodepng's buffer behind `fw89_inflate` (up to 1.5 times that) and the radii
  list (20 KB or 11 KB).
- **Payload:** EL71 RAM-boot debug 4,835,024 to 4,619,248 bytes (−216 KB), S75 4,061,512 to
  3,999,448 (−62 KB); flash images save the same.

## D67. The phone's own file system on /data (sieffs)

*Agent, 2026-12-09, from the owner's request for a driver for the Siemens FFS usable in place of
littlefs:*
- `third_party/sieffs` is the driver: one C library without operating system dependencies (MIT,
  written from facts, no vendor code), with its facts in `doc/stock-ffs.md` there and a
  `differences.md` for where it is not the firmware. It reads and writes the stock layout, ELKA
  (EL71) and SGOLD2 (S75), in the stock order of flash operations, so the stock firmware's and
  node-sie-ffs's volumes are one format with its.
- NuttX's binding is FW89's patch `0005-sieffs.patch` (`fs/sieffs`, compiled from the copy of
  the submodule that `tools/fw89.py` puts at `fs/sieffs/sieffs`). It is the only file system on
  `/data` (D68); how each image mounts it is in D68, D38 and D93.
- The stock firmware's three partitions, written by FW89, stay the stock's: the stock EL71 and
  S75 firmware, run in the emulator over partitions FW89 had written a file into each of, boots
  as on the untouched dump and lists the three files with the same bytes.
- Why over littlefs, `/data`'s first file system, on the EL71: the layout keeps to the M58PR512LE's program regions by
  itself (small records lie in the first 16 bytes of each 32), and a small file costs its bytes
  and one 32-byte index entry, not an erase block.
- Against the findings of the `/data` report (S-lfs-block-size): measured with that spike's
  scenario and NOR trace replay, [spikes/S-sieffs-data-fs.md](spikes/S-sieffs-data-fs.md). The
  EL71's program regions: 88,240 programs, none refused. The 200 small files fit (two blocks);
  no phase erased a block. Against the stock firmware writing the same files over OBEX
  (counted in write-buffer loads): the driver writes less in every phase on both phones, the
  3 MB file 17,586 against 51,075 on the EL71 and 63,128 against 74,150 on the S75.
- A piece a write leaves short of its end waits in the buffer until it is complete, and a file's
  header is written once, at its close or `fsync`: what a file costs does not depend on the size
  of the application's writes. Until then the header on the flash is the file's as it was
  opened: `stat()` and other handles see the old size (`sieffs/doc/differences.md`, W3).
- The original `sieffs_statvfs` reproduced the stock OBEX figures on the same volume
  (EL71 total 17,573,880 bytes, free 6,435,064). The driver's write limit was higher.
- *2026-12-13, sieffs `ce23537`.* `sieffs_statvfs` and the host tool's `info` now estimate usable
  file data after the driver's reclaim and write reserves and each piece's storage costs.
  NuttX rounds down to 1 KiB blocks for `df` and FW89's OBEX service. Metadata, fragmentation
  and record or index limits can reduce what a particular write fits. `sieffs_obex_space` and
  the host tool's `obex-info` retain the stock calculation for comparisons.
- Verified in the emulator: `test/emu/nor_data.py` passes on both boards (a
  preloaded volume mounted without formatting, files kept over restarts, `fw89 rww` without a
  lost tick, 8 power cuts each with every file old or new, `fw89img verify`). The emulator does
  not model the program regions; the driver's host simulator does, and the stock firmware's own
  trace replays under the same rules. Not verified on real hardware.
- *2026-12-10, from the owner's "parity with the firmware, full disk-level compatibility":* the
  driver's mount writes what the stock firmware's boot writes after a cut of power, and only
  then: a cut entry deleted, the second of two records of one id deleted, a cut format or
  reclaim finished (`sieffs/doc/stock-ffs.md`, W2, W4, B4). Without it, a cut in a record's data
  followed by any write of FW89 left a volume the stock firmware restarts on at every boot (W5).
  The scan follows the phone's block table: `first=32` for the S75's stock `FFS_0`. The mount log says how many repairs it made.
- *2026-12-10, same request:* two more of the stock firmware's boot checks the driver now keeps.
  Its mount stops (`0x97`) unless the block with the most free room can take the live records of
  the block it would reclaim next (W6): the driver places a record only where that block can still
  take every other block's, else reclaims or refuses. Its index holds a fixed number of ids per
  volume, and a record past it stops the phone (F14): the stock volumes get `ids=` from the
  phone's drive table (EL71 `0xC400`, `0x3000`, `0x2000`; S75 `0xFFFA`, `0xC00`, `0x1800`). Both
  were seen stopping the stock EL71 at every boot on volumes the driver had filled.
- *2026-12-10, same request:* no operation journal. The stock firmware journals its operations
  of several records (record 1) and completes or rolls them back at boot (`sieffs/doc/stock-ffs.md`
  J1); the driver writes none and leaves the journal to the firmware. Its mount instead mends what
  a cut left of its own operations, from the tree: a half-cleared or half-renamed entry, which
  the phone lists and cannot open, and records nothing reaches, which no firmware would ever
  reclaim. It does nothing while the firmware's journal has an operation in progress. The owner
  chose this over the firmware's journal, which would take the driver much more code and a new way
  to stop the phone, for what is only a cut of power in the middle of an operation.
- *2026-12-10, sieffs `d5f6801` (its `review.md`):* as the firmware, a file has one handle open
  for writing at a time and 25 files at most are open for writing; another is `EBUSY`. A new
  file is written, data, header, entry, at its first `fsync` or its close: until then `stat`
  and `readdir` do not find it, though its name is taken. A record that would fill the record
  index is refused with `ENOSPC`, so a volume no longer becomes unmountable that way; a volume
  already past the index still fails the mount (`SIEFFS_ERR_OVERFLOW`), and the glue retries it
  with twice the slots, as before. The glue keeps each open file in place (the driver holds a
  pointer to a writing handle until its close; `dup` shares it), closes even when the close is
  interrupted by a signal, and refuses `umount` while files are open. The Java bridge fsyncs a
  file it creates, so that `RecordStore.listRecordStores()` lists a store that is open.
- *2026-12-11, sieffs `09aa5b8` (its second and third reviews):* a volume whose pieces are
  larger than `chunk=` no longer mounts (`SIEFFS_ERR_OVERFLOW`): the phones' `FFS_2` has 4096-byte
  pieces on all three boards, so the RAM boot mounts `/config` with `chunk=4096`, and the glue
  retries an `OVERFLOW` with a larger index only when the scan filled the index, otherwise it
  logs `sieffs: <name> has larger pieces than chunk=<n>` and fails the mount (`EINVAL`). A volume
  whose root can't be read, or whose repair the flash refuses, mounts read-only and formatted, so
  `format` never formats over it; a format that would overwrite another volume's blocks is
  refused (`EXIST`), and the glue then leaves the volume mounted empty and read-only. The mount
  line says `not formatted` for a volume without a file system.

## D68. /data is sieffs only; MIDP on /rom

**Owner amendment, 2026-12-13.** For fragmented memory after video, try a 2 MiB MIDlet
heap only if all capacities from 6 through 3 MiB fail. Keep the 1.5 MiB native reserve.
This changes the launch minimum only. See [Java heap sizing](java.md#midlet-heap-after-video-playback).
*Owner, 2026-12-17 (proposed for Java on the S66, 8 MiB; accepted on condition of a
measurement):* on the SGOLD phones the native reserve is 1 MiB and 1.5 MiB (the stock S66's
1500 KiB) is tried after 2 MiB; the S66 RAM boot, 3.1 MiB free, gets 2 MiB, the flash image
3 MiB. The condition: cap the heap at the stock's 1500 KiB if a heavy MIDlet's peak native use
came within 25 % of the reserve. Measured: at most 180 KB (Rayman Raving Rabbits; 1.0 MB free
after the VM starts on the RAM boot, 1.18 MB on the flash image), so the sizing stays
([java.md](java.md#midlet-heap-on-the-s66)).
*Owner, 2026-12-17: Java's folders.* Games go into `Java/<Game name>/` (the `.jar` and `.jad`),
on the phone (`/data/Java`) and on the card (`/card/Java`); FW89 makes only `Java`, never the
stock `Games` or `Applications`, and still reads the stock layouts (SGOLD2: `Games/<Name>`,
`Applications/<Name>`; SGOLD: `Java/jam/Games`, `Java/jam/Applications`), names matched
ignoring case. FW89's own Java files (record stores, options, developer switches) leave the
user's folder for `/data/fw89var/java` (D113; first `/data/apps/java`); *owner: no migration* from
`/data/java`, as no image has been released. Files installs a jar into
`Java/<MIDlet-Name>/`. Details: [java.md](java.md), "Where to put games".
*Owner, 2026-12-17: Java's system properties*, on a static scan of 5,776 MIDlets.
`microedition.platform` stays `FW89 (phoneME CLDC HotSpot)` and never changes once shipped
(Mobipocket Reader binds its books' DRM to it); a suite gets the phone's own
`SIE-<model>/<version>` by its "Phone name" option or a `FW89-Platform: siemens` property,
in the manner of `FW89-Keys`. `com.siemens.OSVersion` answers every suite with the phone's
newest stock version (null stopped MicroReader and Slovarik at start), and Bombus and its mods
get the Siemens key set, as they switch to their Siemens profile once it has a value.
`microedition.encoding` is `ISO8859_1` (the stock's, phoneME's fast path); `microedition.locale`
stays `en-US`. Details and measurements: [java.md](java.md), "System properties".

*2026-12-10, settling D67's open question (whether `/data` takes sieffs by default):*

- **Every image mounts sieffs on `/data`,** in the phone's layout (ELKA on the EL71 and S68,
  SGOLD2 on the S75; `os/nuttx/boards/pmb887x/src/fw89_data.c`, options in
  `configs/common/data.defconfig`). An installed image mounts the stock volumes it recognizes
  (`/data` `FFS_0`, `/cache` `FFS_1`, `/config` `FFS_2`) or one FW89 volume, `FFS_0`, over the
  whole data region; only an entirely erased region is formatted (D93, D96). The EL71's program
  regions are kept by the layout itself ([hw/nor-flash.md](hw/nor-flash.md) fact 16).
- **littlefs is gone:** the `third_party/littlefs` submodule, its NuttX patch
  (`0001-littlefs-metadata-max.patch`), `tools/mklfs` and its host test, the Kconfig choice
  "File system on /data", `configs/sieffs.defconfig`, and `tools/fw89.py`'s `--data-fs` and
  `--data-stock`. There is one build directory per board and build type again (D66).
  `fw89.py mkdata` (was `mklfs`) makes the data image with the driver's `tools/sieffsimg`
  (`build/tools/mksieffs`); `flash` and `run` write it as `OUT/data.img` (or FILE's stem +
  `-data.img`), with the sample music (D37) as before.
- **RAM boot (D38) mounts the phone's own partitions:** `/data` is the stock `FFS_0`, `/cache`
  `FFS_1` and `/config` `FFS_2`, read where the stock firmware keeps them, with each volume's
  `ids=` from the phone's drive table (D67), read-write on the phone's flash since D38's
  amendment of 2026-12-11 (which replaced a first copy-on-write overlay in RAM). A partition that
  is not there mounts empty and read only.
- **The EL71's stock `FFS_0` gets 256 index slots a block:** it holds 11,042 records of the
  stock firmware (EL71v45) and stores files in 1 KiB records, so with data.defconfig's 128 its
  index was full after 1.2 MB of new files; 256 a block is 32,768 slots, 256 KiB of RAM. The
  sieffs glue's `records=` option now counts slots per erase block, as documented (it was taken
  as the total).
- **`statfs` reports 1 KiB blocks** (a large record's region, what a file costs), not the erase
  block. Files' space check counts a folder as one such block.
- **SDK 0.10:** `FW89_NAME_MAX_DATA` is 126 (was 32); names on `/data` fold case (one file,
  kept in the case last given); folders cost no flash block of their own, so the rule "apps make
  no folders of their own" is gone from `fw89/fs.h`. Jar names stay at `FW89_JAVA_NAME_MAX` (39).
  A rename onto a taken name is refused, as the phone's firmware does (sieffs 17ef7ff, D28
  amended 2026-12-11), and `lib/safefile` removes the old version before it renames: the safe
  update scheme of D28 stays.
- **syslog writes each message whole:** a board channel (`src/fw89_syslog.c`) writes each
  buffered message (`CONFIG_SYSLOG_BUFFER`) to `/dev/console` in one write, so the serial
  driver's transmit lock keeps lines of different threads apart and adds the CR. Before the
  channel is registered, and from interrupt context, the default `up_putc` path remains, which
  now adds the CR itself.
- **Tests:** `test/emu/nor_data.py` runs the `/data` acceptance steps on the default debug image;
  `test/emu/ramboot_test.py` runs RAM boot's.

*Amended 2026-12-10, after the owner's S75 RAM boot (FFS_0 with 45,281 records) could not copy
FW89's MIDP jar to `/data` at the start (`fw89_main: midp FAIL -5`) and no MIDlet ran
(`NoClassDefFoundError: fw89/midp/Midp`):* a write into a nearly full stock volume costs far more
than its size (sieffs places each record in the fullest block it fits, B1, and keeps the stock
firmware's room rule, W6).

- **FW89's MIDP 2.0 classes are on `/rom` in every image**, not on `/data`: `tools/romfs.py` makes
  a ROMFS image of `build/midp20/midp20.jar` that `services/init` links in, and the board mounts
  it read only on `/rom` (`os/nuttx/boards/pmb887x/src/fw89_rom.c`, `CONFIG_FS_ROMFS`) through
  a RAM disk over the image's own bytes, read in place: from the flash in a flash image, from
  SDRAM in a RAM boot. `JAVA_MIDP_JAR` is `/rom/midp20.jar`. A RAM boot copies nothing
  (`services/init/src/ram_java.c` is gone), and `fw89.py flash` no longer adds the jar to the
  data image, which leaves an erased region erased again (`nor_data.py`'s overhead step).
  javad makes `/data/apps/java/rms` when a MIDlet starts. Console: `rom: /rom romfs, <k> KiB`,
  `fw89_main: midp <k> KiB in /rom`.
- **A MIDlet's heap** is probed from 6 MiB down to 3 MiB with 1.5 MiB kept free beside it for
  the VM and the running services (with 512 KiB a 6 MiB heap on the S75 starved the GSM stack,
  [ramboot.md](ramboot.md)); the owner's amendment above adds 2 MiB as the last try.
- **Tests:** `test/emu/ramboot_test.py` fills a copy's FFS_0 first (EL71, S75; about the owner's
  45,000 records on the S75, 300 KiB free; `test/emu/sieffs_fill.c`, built at test time), checks
  that MIDP is on `/rom`, runs a MIDlet of the phone's own `/data/Games` on it (`fw89 java
  midlet PATH`), and last fills `/data` until a write is refused with `ENOSPC`, printing how much
  fitted. `--stock-data` leaves the FFS as it is.

## D69. The S68 is the third board

*Owner, 2026-12-10: "FW89 on the BenQ-Siemens S68, first in the emulator".* The S68 is a board,
not a build option (D66): `boards/s68.toml`, `tools/fw89.py --board s68`, the same image as the
other two, chosen by boardgen's tables. Facts: [hw/board-s68.md](hw/board-s68.md).

- **An ELKA phone with the S75's screen size.** Flash, bootcore, kept regions and the EBU sequence
  are the EL71's (but for the burst timing and the flash's RCR); the flash map is the EL71's. The
  UI uses its 132x176 layouts and resources, as on the S75.
- **No memory card.** The phone has no slot, but the bsp's ELKA include gives it one (an emulator
  gap). The overlay says `[card] slot = false`: `FW89_BOARD_HAS_CARD` 0, `platform/sd` finds no
  card without touching the MMCI, and tests that need a card skip on the S68 with that reason.
- **Keys follow the stock key codes (D20):** the S68's keypad has no OPERATOR or TASK switch, so
  it has no music key (the `music` role is now optional in boardgen); the app switcher is the side
  key with code 0x14 (the S75's camera key; the S68 has no camera), play/pause the one with 0x15.
- **Display:** a driver of its own for the Epson L2F50333T (`platform/display/l2f50333t.c`) that
  sends the stock S68's set-up bytes and timing; the DIF and DMA use the EL71's FIFO and burst.
- **Radio:** the S68's transceiver is the HD155165BP. hal/rf takes the stock S68's init
  telegrams, TX_OFFSET ranges, start-up gain and transmit R3 (board-s68.md facts 73–77); layer 1 is
  shared, with the init count and the scan's reference level from hal/rf.
- **Audio:** the EL71's PMIC route (MONO_CONTROL 0x02, no I2S_TX) with the stock S68's own
  loudspeaker steps. RAM boot allows only the stock S68's PMIC values (D38): loudspeaker
  playback at every rate, mono through DAC_CONTROL 0x72 as the stock. The headset is refused in
  an S68 RAM boot until a stock trace shows its playback values.
- **DSP:** the S68's startup stream is the S75's, so it takes the S75's personality until a
  stock S68 player trace says otherwise.
- **/data:** sieffs in the ELKA layout. RAM boot mounts the stock FFS_0/1/2 with the ids of the
  S68's drive table, which are the S75's.


## D70. The CPU clock governor: 6.5 MHz while idle, as the stock

*Owner, 2026-12-10: "battery, stock-like"; minimum-speed requests for services only, no SDK
change; proof on hardware by powerd's battery lines with the governor on and off; all three
boards.* Facts: [hw/clocks.md](hw/clocks.md) facts 13–20 and "Idle".

- **The running clock stays 208 MHz (D65)**, or the user's cap (D65's last point, "The cap"
  below). Only the idle thread lowers it: NuttX's `up_idle()`
  masks IRQ and calls `cpu_idle()` (platform/cpu), which waits for an interrupt through
  `hal_clock_wait()` at the lowest level allowed. The levels are the stock's: **6.5 MHz** (SDRAM
  in self-refresh, CGU_CON2 CPU / 4 with the EBU on the AHB, CGU_CON1 AHB on the oscillator; from
  SRAM), and the CPU divider alone for **52** and **104 MHz**; **208 MHz** is a plain wait.
- **Back at the running clock before any handler**, as the stock: IRQ and FIQ stay masked across
  the wait, the clock and SDRAM are restored (CGU_CON1 and CON2 as read at the wait's start, so
  with the cap's divider), and the interrupt is taken after `up_idle()` unmasks. Nothing is
  restored in the IRQ entry, so no handler (layer 1's frame interrupts, the DSP's, the display's)
  ever runs slower than the cap. No peripheral clock changes (clocks.md's dependency table): the tick,
  the STM, baud rates, I2C and the display bus are untouched; nothing is re-derived.
- **Not NuttX's PM framework** (`CONFIG_PM`): its states and activity counts are for decisions
  over seconds, while the stock decides at every idle entry; the requests come from services,
  which may not include NuttX headers anyway; and the whole policy is one comparison.
- **Requests** (`platform/cpu.h`, internal, not in the SDK): a client asks for a minimum idle
  level; the highest wins. audiod holds 52 MHz while the DSP plays (out_dsp's start to stop),
  javad while a suite runs and is shown (vm_run; *owner, 2026-12-11: "allow dropping below
  java=52 if the java app is minimized", "the app/game doesn't have to know"*: Java's pause and
  resume tell javad through `fw89_java_shown`, SDK 0.16, and a minimized run holds nothing
  while the MIDlet sees no change; every run starts shown; a call or the switcher in front is
  not minimized), layer 1 during the scan, the synchronisation and a dedicated
  or packet channel. **Layer 1 holds nothing while camped**: the stock idles at 6.5 MHz between
  frame interrupts while camped (fact 18), and the wake costs microseconds. **The UI holds
  nothing**: animations and scrolling run on threads at 208 MHz, their timer wakes the CPU at full
  speed, and the display's DMA is covered by the next point.
- **A running DMA channel forbids self-refresh:** the 6.5 MHz level falls back to 52 MHz while
  DMAC_EN_CHAN shows one (the display's and the card's transfers), checked in the HAL with IRQ
  masked, where the stock has a veto word (fact 16).
- **Runtime switch, no build variant (D66):** `fw89 governor on|off` (on at boot); off, the idle
  thread waits at the running clock as before. `fw89 cpu-info [reset]`: time and waits per level,
  switches, worst switch times, the requests, the cap (`mhz=` on the running line).
- **The cap** (D65): no request goes above it (a request for 208 MHz under a 104 MHz cap waits at
  104, a plain wait), with the governor off the waits are at the cap, and a wait at the cap is
  not a switch. The policy keeps the next wait's level, updated by every request, switch and
  cap change, so the idle path reads one byte instead of comparing the requests.
- **What the cap costs** (emulator, EL71 debug, 2026-12-11; clocks.md "The running clock's
  cap"): at **104 MHz** `telephony.py --both` (registration, number, GPRS, a call, GPRS again)
  and audiod pass as at 208 MHz, the Osmocom call (`gsmnet_call.py`) passed 1 of 2 boots, and
  Java runs at half the speed (a minimized tick MIDlet's 100 ms ticks take 210 ms: the debug VM
  needs about 80 % of 208 MHz). The failed boot is the SIM: its T=0 bytes are polled with
  interrupts on (one every 118 µs), and a longer preemption loses one; layer23 then resets the
  card, and a mandatory file (the IMSI there) fails ("SIM failed, replace SIM"). 8 boots at
  once on the built-in cell lost no byte at 208 or 104 MHz; at **52 MHz** all 8 reset the card,
  one fatally. **52 MHz is therefore not in Settings**, only `fw89 cpu max 52` for experiments;
  the ARM decoders also need up to 54 % of real time there (Vorbis) before layer 1's share.
  Lifting the cap while a call, audio or the SIM runs was not chosen: the SIM is read at any
  time and audio and layer 1 are most of what the phone does, so a 52 MHz cap would hardly
  apply. The SIM's receive (an interrupt or the cap lifted for an APDU) is the open point that
  decides whether 104 MHz is as safe as 208 (proposed in the work's report).
- **Amended 2026-12-11 (owner's plan): the SIM at any cap.** Both are done, and the lift stays
  as a safety net with the interrupt. **The lift:** `CPU_CLIENT_SIM` is the one request that
  raises the running clock, not only the waits. platform/sim asks for 104 MHz from the start of
  each ATR and APDU to its end, and the running level is the cap or that request, whichever is
  higher (`cpu-info: clock cap=52 run=104` during an exchange). **The interrupt:** hal/src/sim
  unmasks the module's ERR and OK interrupts as the stock does (IMSC = ERR | OK,
  gsm-l1-calibration.md facts 12 and 15). The handler moves each received byte from RXB to a
  512-byte ring, and the reader sleeps on a semaphore, so a held-off reader loses nothing and a
  byte that arrived is never failed by a timeout seen after a preemption. The module has a DMA
  request for OK (DMAE), but the stock doesn't use it for the SIM, and one interrupt per byte at
  about 7 kHz is cheap. With the cap at 104 MHz the stock's own running state (D65 amended), 8
  boots at once at 104 and at 52 MHz on each board had no SIM reset (48 of 48). The emulator's
  card waits for RXB to be read, so it can't show an overrun
  ([emu-gaps/2026-12-11-sim-card-waits-for-rxb.md](emu-gaps/2026-12-11-sim-card-waits-for-rxb.md)).
  The old 52 MHz resets came with the CPU divider / 4 on the 208 MHz AHB; at the new 52 MHz
  state the polled receive with no lift was clean too in 8 boots. **52 MHz is now in Settings**
  (D65 amended). Its known cost in the emulator: GPRS after a call fails on all three boards
  (`telephony.py --both`, 3 of 3; it passes at 104 and 208), and the ARM decoders need up to
  57 % of real time (AAC) before layer 1's share (clocks.md "The running clock's cap").

- **Proof:** the clock HAL suite (all levels, restore before the handler, SDRAM contents), the
  host test of the policy, `test/emu/cpu_test.py` (idle residency, off/on, audiod's request
  without underruns), `test/emu/java_hidden_test.py` (javad's request gone while a MIDlet is
  minimized, its waits at 6.5 MHz and its own thread on time; 52 again, keys and frames once
  back), the telephony run (registration, location update and PIN pass; GPRS after
  a call fails in the emulator whenever the CPU clock changes,
  [emu-gaps/2026-12-10-cpu-clock-change-time.md](emu-gaps/2026-12-10-cpu-clock-change-time.md),
  not worked around). The emulator models neither current nor SDRAM self-refresh
  ([emu-gaps/2026-12-10-sdram-self-refresh.md](emu-gaps/2026-12-10-sdram-self-refresh.md)):
  the saving and the self-refresh are proven on the owner's hardware (clocks.md, "Hardware check
  for the owner").

## D71. PC file access: the Siemens OBEX server on the cable's port

*Owner, 2026-12-10: "OBEX compatible with Siemens"; the stock phones' PC tools must browse, read
and write FW89's files; sieobex is the test client against FW89 and the stock.* Details and the
measured stock behaviour: [obex.md](obex.md).

- **Transport: the data cable's serial port only.** Bluetooth and IrDA are not covered (no
  drivers). *Amended by D126:* at 115200 from the start, and faster for a session through
  `AT+IPR`.
- **The protocol is the stock's,** measured on EL71v45 and S75v40 in the emulator: AT, then
  `AT^SQWE=3` into raw OBEX with the FlexMem target, the guarded `+++` back; the folder listing,
  capacity query, move/copy and response codes as the stock answers them. `AT^SBFB=1` gives BFB
  framing (the stock goes to BFC mode, which FW89 doesn't implement). Deviations are listed in
  obex.md and are all on input the stock mishandles (an offset past the end, names the XML must
  escape, a PUT into the root).
- **One port for the console, the log and the PC.** /dev/ttyS0 is the UART, /dev/console a gate
  in front of it (`CONFIG_PMB887X_CONSOLE_GATE`, FW89 configs only) that
  `platform_console_mute()` silences; syslog writes the UART directly and checks the same flag, so
  kernel threads don't carry a second file layer. obexd reads every byte in raw mode and echoes itself; AT
  lines are answered, other lines go to the debug command loop (debug) or are dropped (release).
  The log is muted during OBEX and for 10 s after the last AT command. So the debug console, the
  emulator tests that drive it and a PC tool share the port without a switch.
- **Back to AT without `+++`:** with no OBEX session open, a letter switches back to AT (the stock
  would wait for a 0x540D-byte packet), because node-sie-serial leaves without the escape when it
  can't set DTR.
- **Folder map:** Data → /data, Cache → /cache, Config → /config, MMCard → /card; a root folder
  is listed only while mounted. Capacity and free space come from `statfs()` (1 KiB blocks on
  sieffs), not the stock's own byte count.
- **Writes go through the file system only,** so RAM-boot images stay free of flash write and
  erase code (D38).
- **Layering:** the protocol is lib/obex (POSIX, host-tested with ASan and UBSan, fuzzed); the
  port is services/obexd; NuttX is touched only in the chip's serial driver. The UART's receive
  buffer holds a whole request (9216 bytes): with 256 an 8 KiB PUT lost bytes while obexd was
  held off.

## D72. Stopping a Java run: ask, then force, then refuse

*Owner, 2026-12-11: a MIDlet killed from the task manager must really end, the next one must
start fresh with its own screen, and the UI must never show a dead MIDlet's screen; if the VM
can't be reclaimed, say so and refuse new starts.* Details: [java.md](java.md), "Stopping a
program that never yields".

- **Three steps on javad's clock.** A MIDlet gets `destroyApp()` for 1 s
  (`JAVA_MIDLET_STOP_MS`); then the VM is stopped at its next time slice (`JVM_Stop()`, the
  interpreter yields on the VM's tick at every branch) and gets 2 s (`JAVA_VM_STOP_MS`); a run
  still going after that is **stuck**. javad answers other requests meanwhile; the stop request
  is answered when the run has ended (0) or when it is stuck (`-ETIMEDOUT`).
- **Stuck refuses, it does not tear down.** A run that missed both steps is in native code that
  does not return; its thread can't be ended from outside on NuttX without leaving the VM's
  locks and heap in an unknown state. So the run keeps its memory, the status is
  `FW89_JAVA_STUCK`, every new run gets `-EBUSY`, and Java shows why. It clears when the run
  ends; a restart always clears it.
- **The tick has its own priority** (`JAVA_TICK_PRIORITY`, one above the VM's 50): without
  time slicing it is what lets a computing Java thread see a stop at all.
- **The UI shows a MIDlet's screen only for a run it started,** and starts the next run only
  after the last one ended.

## D73. Java key codes: one maker's set per suite, the Siemens set by default

*Owner, 2026-12-11: make as many J2ME games work as possible; pick the Siemens key codes on
Siemens hardware.* Details: [java-vendor-api.md](java-vendor-api.md), "Key codes"; the stock
facts: [java-siemens-keys.md](java-siemens-keys.md).

- **Problem.** MIDP fixes the codes of the digits, `*` and `#` only. A game compares
  `keyPressed`'s code with the soft keys and joystick codes of the phone it was written for:
  Siemens -1/-4, -59 to -62 and -26; Nokia (and Sony Ericsson and Samsung) -6/-7, -1 to -4
  and -5; Motorola -21/-22, -1/-6/-2/-5 and -20. No single set serves them all, because the
  sets overlap (-1 is the Siemens left soft key and the Nokia up key).
- **Decision: one set per suite, chosen before the MIDlet is made.** javad scans the suite's
  classes (`keyscan.c`). It looks at the codes they push or switch on (three of the Siemens
  arrows, both Nokia soft keys, Motorola's three keys) and then at the vendor API they name.
  The Siemens set is the default, being the hardware's own. The stock phones' behaviour comes
  with it: the soft keys report FIRE, and `getKeyName` gives the stock names. A
  `FW89-Keys` attribute overrides the choice.
- **A GameCanvas that suppresses key events** (*2026-12-11*): with the Siemens set it still
  gets every key in `keyPressed`, as on the stock S68, whose own Chess Master reads all its
  keys there ([java-siemens-keys.md](java-siemens-keys.md)). With the other sets it gets MIDP
  2.0's rule: the game keys are suppressed, but the soft keys never are. Before this, FW89
  suppressed every key, and Chess Master could not answer "Enable Sound?".
- **The Siemens API alone decides before Nokia's and Motorola's codes** (*2026-12-11*): a
  suite that names `com.siemens.mp` and no other maker's API gets the Siemens set even when
  its code pushes -6 and -7 or -20 to -22. Such a suite was written for Siemens phones, which
  gave it the Siemens codes; the stock S68's Survival Dictionary (Softex Digital) got the Nokia
  set from its error codes -6 and -7 (owner's log), Emergency Phone Book the Motorola set
  from layout offsets. A suite that names another maker's API too keeps the code rules.
  Over the corpus this moves 137 of 5,332 suites; the ones with earlier results were rerun
  ([java.md](java.md), "The phones' own MIDlets").
- **Rejected:** sending several codes per key (games act twice); a fixed Nokia set (the
  hardware is Siemens and stock Siemens games would break); asking the user per game (a
  setting nobody knows how to answer, which the scan answers for nearly every suite).
- **Cost:** the scan inflates each class of the jar once at start, in C, before the VM
  loads any of them.

## D74. Java screen size: a game centred at its own size, the rest black

*Owner, 2026-12-11: a screen-size policy (centred, scaled or full screen), documented.*
*Amended 2026-12-17 (owner): "For games that require smaller screens, can we stretch them to
full screen (or close) on 240x320", per game, fit with the aspect kept by default.* The window
of a canvas smaller than the screen is now scaled up (the "Scaling" item below); "Rejected:
scaling" is withdrawn.
*Amended 2026-12-11 (owner): "Yes, center the games."* This replaces the first answer
(the whole screen, every game drawn from the top left, nothing moved or scaled; centring left
open because a game's size was not known). Details: [java.md](java.md), "Screen size".

- **Facts.** The stock EL71 gives a canvas 240x264 in normal mode and 240x320 in full-screen
  mode; the S75 gives 132x154 and 132x176 ([java-siemens-keys.md](java-siemens-keys.md)).
  Of the 172 games that worked in the corpus sample on the EL71, 24 draw over the whole screen
  and 61 over most of it. 87 draw only a top-left area sized for another phone (176x208,
  132x176, 128x160, 128x128, 101x80). Of those 87, 49 never ask for the canvas size, and 38
  ask and draw small anyway. Of the base sample's 231 jars, 87 never call `getWidth()` or
  `getHeight()` of a canvas (the jar scan below).
- **Decision: a canvas is shown in a window of the screen, centred, the rest black.** Each
  suite has a "Centre on screen" option (Java, Options on the list; kept per suite in
  `/data/apps/java/options`, `fw89_java_options_set`, SDK 0.15):
  - **Automatic** (the default). A suite that never asks a canvas for its size is centred at
    the size its drawing shows. javad's jar scan (`keyscan.c`, beside D73's key codes) looks
    for method references to `getWidth()I` or `getHeight()I` on `Displayable`, `Canvas`,
    `GameCanvas` (MIDP's or Siemens'), Nokia's `FullCanvas`, or a class of the jar that
    extends one of them through the jar's own superclasses. The size is that of the first
    **full frame**: one fill or image that covers the canvas from (0, 0) to a phone's screen
    size, 96x65, 101x64, 101x80, 128x128, 128x160, 132x176, 176x208 or 176x220, give or take
    4 pixels (`fw89.midp.Centre`). Until then the game is drawn from the top left as before;
    a later full frame of a larger size moves it again, a smaller one never. A suite that
    asks for the size has the whole screen, as before.
  - **On**, at a size the user picks: 128x128, 128x160, 132x176 (the default) or 176x220.
    The canvas is that size for everything that tells it: `getWidth()`, `getHeight()`, the
    `Graphics` that `paint` gets (its clip and bounds), `sizeChanged`, a `GameCanvas`'
    buffer. MIDP 2.0 asks that `getWidth()` and `getHeight()` give "the displayable area
    available to the application" and that the `Graphics` of `paint` cover that area: here it
    is the window, and it does not change during a run, so `sizeChanged` is not called again.
    A size larger than the screen (176x220 on the S75) is the whole screen.
  - **Off**: the whole screen from the top left, whatever the suite does.
- **Black around the game, not the theme's background:** the frame buffer is the MIDlet's
  alone (the UI shows it full screen), black is what the stock phones show beside a smaller
  picture, and a game's own colours sit badly next to the wallpaper or the theme's surface.
- **Input:** keys carry no position, so they reach a centred canvas unchanged; FW89's phones
  have no pointer (`hasPointerEvents()` is false), so there are no coordinates to move. Forms,
  lists, alerts and text boxes keep the whole screen; the commands' menu over a canvas opens in
  the middle of the game's window.
- **S75 and S68:** a game of their screen's size fills it, as before: its full frame is the
  screen. Only a game for a smaller phone (128x128, 128x160) is centred there.
- **Rejected:** the bounding box of everything drawn (sprites that leave the screen, a scrolling
  background and FW89's own command menu make it too large: in the corpus screenshots a
  132x176 game with its menu open spans 150x182); the first frame whatever it shows (a splash
  centred on the game's screen is smaller than the screen); a guessed size for suites that ask
  (they were told 240x320; 38 of them draw small anyway, which is what the option is for);
  the stock normal-mode size (games that ask would get less room). A
  per-suite `FW89-Screen` or Nokia's `Nokia-MIDlet-Original-Display-Size` attribute: no jar of
  the corpus has one.
- **Corpus.** On the EL71 (base sample, against round 3), 54 of the 87 suites that never
  ask are centred (53 working). None got worse: the 189 that worked still work. About ten
  still sit at the top left because they draw the frame in tiles: the option is for them. On
  the S75 (its 50 jars) the 43 that worked still work, and one 101x80 game is centred.
- **Fixed on the way:** `Display`'s flush passed offset 0 for every region, so a partial
  repaint showed the buffer's top-left pixels at its place.
- **Scaling (2026-12-17).** A canvas window smaller than the screen is shown larger, per suite
  ("Scale to screen", `scale=` in the options file, `fw89_java_options.scale`, SDK 0.44):
  **Fit** (the default) as large as the screen holds with the aspect kept, by whole factors
  when they reach the screen's edge, else by any factor, and not at all for less than a quarter
  larger (a 128x128 game on 132x176); **Smooth**, Fit's size through an area filter (a screen
  pixel that straddles two of the game's is their blend in quarters, the others are copies);
  **Whole steps only** (sharp, black borders); **Fill the screen** (aspect not kept); **Off**
  (D74 as before). *Owner, 2026-12-17:* Fit stays the default but takes the cheap resize,
  the nearest pixel repeated with no blending, so that games are not slowed; the blended
  filter is the separate, non-default Smooth. Fill and Whole steps use nearest pixels too. The canvas keeps its size: `getWidth()`, `getHeight()`, the clip and a
  `GameCanvas`' buffer are the game's, only what the screen shows grows, so no game sees a
  difference. javad scales while it writes a flush into the screen-sized frame
  (`services/java/src/frame.c`), only the destination pixels over the region flushed; the UI
  and the direct DIF send are unchanged. Rejected: scaling in the UI's LVGL path (it would
  give up the direct DIF send, D88); bilinear filtering with full weights (12.1 ms against
  9.5 ms a 240x284 frame in the emulator, and it blurs every edge); the DIF or a DMA scaler
  (none known on the PMB887x). Cost (V-Rally, 176x208 to 240x284, EL71 emulator, a write):
  Fit 2.2 ms, Smooth 8.2 ms, Off 0.57 ms ([java.md](java.md), "Scaling").

## D75. MIDI: the DSP's own synth with the stock bank, the bank never committed

*Owner, 2026-12-11: "Have another agent implement midi playback for the player and java apps.
The midi bank already exists in the DSP, so play it the same way stock does." Earlier, on the
bank: "For midi, can we use the bank that's already in the firmware then. It should be on the
flash somewhere when booting from RAM. And for the full image have an option to copy it also
(default to a free bank)".*

- **Facts** ([hw/dsp-midi.md](hw/dsp-midi.md)). The stock phones don't render MIDI on the ARM:
  the DSP's mask ROM has a wavetable synth (command 50 turns it on, 28 loads the waves, 45 its
  buffer), and the ARM sends it records every 20 ms. The instrument bank (a 0x112D-word table
  and 0x155D words of waves) is in the stock firmware, the same bytes in the EL71, S75 and S68
  versions checked, at a different address in each.
- **Decision: MIDI plays the stock way.** `lib/midi` reads the SMF and writes the synth's
  records; `platform/dsp/midi.c` follows the stock start, download, frame and stop sequences;
  audiod plays MIDI files and Java's MIDI data as tracks (doc/audiod.md "MIDI", java.md
  "Sound"). The encoder is FW89's own, written from the traced records and checked against
  them (drum pans are FW89's own table).
- **The bank is the owner's, never committed** (as D19's other stock blobs):
  - **RAM boot:** the stock firmware is still in the flash, so `midi.c` finds the bank there by
    content: the table's first index words, then the SHA-256 of the whole bank.
  - **When:** *Owner, 2026-12-11: the search "must not run at start. Postpone it until the
    first MIDI is played, then cache the result for the session"; it must not block the UI or
    audiod's other work, and without a bank every play must fail quickly.* The first MIDI
    track starts the search on a low-priority audiod thread and waits for it; the result, or
    its absence, is kept until the next start (doc/audiod.md "MIDI").
  - **Full image:** `tools/fw89.py flash --stock-midi-bank` (fw89img `build-flash
    --stock-midi-bank`) copies it from the fullflash into the stock region, entry type 2
    (`midi-bank`). **Off by default**, as the owner asked.
  - **The default, a free bank**, is not made yet: a generator in the repository that writes a
    bank of FW89's own (MIT) in the DSP's format. Until it exists a full image built without the
    option has no MIDI: a MIDI track fails to open, and Java's MIDI players fall back to silence.
- **One sound at a time.** The synth and the PCM path share the DSP's audio path; a MIDI track
  is audiod's current track, so a game's sound replaces the music, and a sound a game starts
  takes the synth from the one playing (that player hears `STOPPED`).
- **Calls.** Layer 1's traffic channel claims the DSP's XRAM (`dsp_xram_claim()`). The synth's
  buffer (D:4B6D–506C) is outside the areas the stock call code writes, but a call with MIDI
  was never traced, so MIDI stands aside while a claim is held. A ringtone before the traffic
  channel is not affected.

- **Update, owner, 2026-12-14:** "midi should be included by default (from Siemens bank)".
  `fw89.py flash` and `run` now copy the stock bank unless `--no-stock-midi-bank`; fw89img's
  own `--stock-midi-bank` stays explicit.

- **Amended by D124 (2026-12-18):** the bank is bundled into every image and RAM payload from
  `FW89_FULLFLASH_<PHONE>` at build time; `midi.c` reads only that copy (no stock region, no
  RAM-boot search, no run-time SHA-256). The look-up still runs at the first MIDI play.

## D76. Pictures: small decoders behind one streaming scaler, nine formats

*Owner, 2026-12-11: "an image viewer for file explorer. Support as many formats as reasonably
possible without using up too much flash space. At minimum png, gif, jpg, webp".* Details:
[mediad.md](mediad.md), "Pictures"; the viewer's screens: [ui/README.md](ui/README.md),
"Pictures".

- **Decision: one decoder per format, the smallest that is maintained, fuzzed by others and
  streams where it matters**, behind `mediad/picture.h` (SDK `fw89/picture.h`, 0.18):
  - JPEG: TJpgDec (already in the image for covers) for baseline, scaled 1/2-1/8 while it
    decodes; stb_image for progressive JPEGs and the kinds TJpgDec refuses, whole.
  - PNG: FW89's own row decoder on miniz's tinfl (4.2 KB), since lodepng (in the image for
    covers, 20.9 KB) and stb_image both inflate the whole file into memory first.
  - GIF, BMP, TGA, PNM: stb_image v2.34 (one copy, 18.9 KB with its JPEG).
  - WebP: SimpleWebP (25.8 KB, lossy and lossless; animated WebP refused).
  - WBMP, ICO/CUR: FW89's own (0.4 KB; an ICO's entry goes to the PNG or BMP decoder).
  - The flash cost, with the viewer: 72 KB (EL71 +72,040 bytes, S75 and S68 +72,264).
- **Memory first:** sides past 16384, more than 64 MP streamed or 4 MP decoded whole are
  refused before anything is allocated ("Picture too large"); a decoder's estimate must be
  free with 1.5 MiB to spare ("Not enough memory"). Every decoder feeds one row-streaming box
  filter, so only the copy that fits the box stays.
- **Rejected:**
  - libwebp 1.6.0 (decoder only, 53.0 KB: 28 KB more than SimpleWebP). It is the better
    fuzzed one and the way back if SimpleWebP shows more bugs (one was found here, below).
  - jebp (5.9 KB: no lossy VP8, no extended VP8X files, no colour-indexed lossless), gifdec
    (9.0 KB for GIF alone; stb's GIF is 3.2 KB on top of its JPEG), uzlib (2.4 KB, less
    fuzzed than tinfl), stb_image's PNG (8.8 KB, and whole), PSD and PIC (26 KB; no one
    copies them to a phone).
  - LVGL's decoders: `services/` may not use LVGL (architecture §2), and they decode whole.
- **Upstream bugs found by the fuzz, patched in `third_party/` (PROVENANCE):** SimpleWebP's
  `proxy_read` read past its buffer at the end of input; stb_image 2.34's progressive JPEG
  early-out (commit 3f9200a) fails valid progressive JPEGs with "bad huffman code" (reverted).
- **Thumbnails** in Files are not part of this: they would cost a decode of every picture of
  a folder (seconds for a large photo on the phone) and a cache like mediad's `thumbs.pack`,
  about 2.6 KB a picture at 36x36 on the EL71.

*Amended 2026-12-11 (owner, coordinator): JPEG through libjpeg-turbo.* Photos from a Siemens
phone's own camera (1280x1024 baseline) showed "The file is damaged or incomplete": they have
one Huffman DC/AC table pair (id 0) for all three components and component ids 0, 1, 2, and
TJpgDec takes chroma's tables from id 1 whatever the frame says (`JDR_FMT1`). Rather than patch
TJpgDec, the owner chose the decoder every other JPEG reader is measured against:

- **libjpeg-turbo 3.2.1, its libjpeg API decoder only** (`third_party/libjpeg-turbo`,
  PROVENANCE; IJG License): 8-bit samples, baseline, extended and progressive, Huffman and
  arithmetic, every sampling, CMYK and Adobe's inverted CMYK. No SIMD (none for the ARMv5TE), no
  encoder, transcoder, TurboJPEG API, 12/16-bit or lossless. It is the one JPEG decoder for the
  picture viewer and wallpaper, covers and folder thumbnails (`mediad`) and Java's
  `createImage`; TJpgDec and stb_image's JPEG are gone (stb stays for GIF, BMP, TGA, PNM).
- **Flash:** ARM code at -O2 (smaller than Thumb-1 at -Os here), the release image +87 KB
  net: EL71 6,798,148 to 6,885,220 bytes, S75 5,304,536 to 5,391,592. Static RAM unchanged.
- **Memory:** FW89's hooks for its memory manager count a decode's heap and hold it to a cap:
  `PIC_JPEG_HEAP` 16 MiB for pictures, 1.5 MiB for covers and thumbnails (mediad's counted
  allocator), 4 MiB for Java. A progressive file's coefficients (about 3 bytes a pixel) must
  also leave 1.5 MiB of the heap free. It decodes at the smallest M/8 scale that covers the
  box, so a baseline photo of any size costs its MCU rows: 125 KB peak for 12 MP on the EL71.
- **Too large:** a progressive photo past the cap or the free heap shows its Exif thumbnail,
  marked as a preview (a toast, and *Shown: Its preview* in Info); without one, "Picture too
  large".
- **Damaged data:** errors return through setjmp/longjmp (FW89's own for the phone, since
  NuttX has none here and GCC's builtins don't interwork with the Thumb callers), never
  `abort()`; warnings don't fail a decode, and rows decoded before an error stay shown, the
  rest grey. Exif orientation as before.
- **Measured** in the emulator (`fw89 pictures state`, the phone's clock; peak heap of the
  decode): the owner's 1280x1024 photo from a Siemens phone's camera 2.2 s / 131 KB on the EL71,
  1.2 s / 56 KB on the S75 (the generated file with its layout, smoother: 680 and 360 ms); 12 MP baseline 15.9 s / 125 KB and 6.8 s / 59 KB; 1600x1200 progressive
  2.2 s / 5.9 MB and 1.5 s / 5.8 MB; 12 MP progressive (its preview) 110 ms and 100 ms.

*Amended 2026-12-11 (owner, round 2): GIFs, speed and zoom.* "GIF files on EL71 RAM boot all
show not enough memory", "it takes 4 seconds to load images from phone camera", "the center key
in image viewer [should] zoom in, or zoom out if already zoomed in" and "zooming in reopens
again".

- **GIF is FW89's own decoder** (`gif.c`, MIT) in place of stb_image's, which took 12 bytes a
  pixel and the whole file (16 MB for a 2000x2000 still). A still streams its rows into the
  scaler (an interlaced one in bands of 1 MB, the file read once a band), an animation keeps one
  RGB565 canvas of its size (animations past 4 MP: "Picture too large"); memory follows the
  picture, never the file or its frames. stb stays for BMP, TGA and PNM.
- **The reserve is not one block:** `pic_room` (and libjpeg-turbo's hooks) want the decode's
  estimate in one free block and 1.5 MiB more free anywhere (NuttX's `mallinfo`). Before, the
  estimate plus 1.5 MiB had to be one block, which a heap cut into pieces lacks: the likeliest
  cause of the RAM boot's "Not enough memory", which the emulator's RAM boot did not reproduce.
- **Nothing slow on the UI thread:** the probe and the folder's listing moved to threads;
  decodes run at priority 95, below the UI and powerd (100); the progress dialog shows only when
  nothing is on screen and redraws at most every 250 ms. Before, a decode in memory-timing mode
  starved powerd until the watchdog switched the EL71 and the S75 off (the owner's photo).
- **Faster decoding:** JPEG at the smallest M/8 scale with the fast integer IDCT and plain
  upsampling; the viewer takes that scale's RGB565 straight from libjpeg-turbo
  (`PIC_OPEN_NATIVE`, SDK 0.32) and shows a camera photo's Exif thumbnail at once
  (`PIC_OPEN_PREVIEW`). The pictures before and after are decoded while idle and up to 640 KB of
  fitted copies kept: stepping and coming back show them at once.
- **Zoom never reopens:** Centre goes from Fit to 1:1 (2:1 for a picture that fits) and back;
  `#`/`*` step through Fit, its doublings, 1:1 and 2:1; full screen moved to `9` (and Options).
  A zoom draws the fitted copy enlarged at once, then a sharper copy decoded behind it (no
  dialog) replaces it: the whole picture when it is at most four screens, else a window of 1.5
  screens around the view (`crop`, SDK 0.32: JPEG skips the columns and rows outside it), decoded
  again when a pan leaves it. For a 12 MP photo, 1:1 shows its own pixels.
- **Measured** in the emulator in memory-timing mode (`PMB887X_MEMORY_TIMING=1`, `fw89 pictures
  state`): the owner's 1280x1024 photo (no Exif thumbnail) 1.21 s on the EL71 and 0.83 s on the
  S75, where the old viewer switched both phones off; Centre 1:1 at once (drawn in 100 ms and
  30 ms), sharp after 0.47 s and 0.32 s, back to Fit at once; a step to a kept neighbour at once.
  12 MP baseline: its thumbnail at 0.16 s and 0.23 s, the whole picture at 4.05 s and 4.14 s,
  1:1 sharp after 1.57 s and 1.34 s.
- **Flash:** release images EL71 7,673,092 to 7,690,516 bytes (+17.0 KB, the magnifier icons'
  five sizes among it), S75 6,179,472 to 6,190,640 (+10.9 KB), S68 6,164,056 to 6,175,224
  (+10.9 KB). Static RAM unchanged.

*Owner, 2026-12-12:* round 2's choices confirmed: full screen on `9` (Centre zooms), up to
640 KB of fitted neighbours kept, animations limited to 4 MP.

On 2026-12-13 the owner requested that `#` toggle full screen. Keep `9` as an alias
and move stepwise zoom-in to the unused `7`, above zoom-out on `*`. Centre still
toggles between fit and zoom.

## D77. Video: FFmpeg whole, the sound through audiod

*Owner, 2026-12-11: "A: FFmpeg whole"*, after the survey
([spikes/S-video-decoders.md](spikes/S-video-decoders.md)). The same day, on the brief's questions:
the licence comes after performance, compatibility and quality, and LGPL FFmpeg is fine; when
decoding is too slow, drop frames and keep the sound in sync and continuous; the formats are
3GP, MP4/M4V, AVI, FLV and MKV/WebM with H.264, H.263, MPEG-4 Part 2 (Xvid, DivX), MJPEG and
VP8, and AMR-NB, AAC, MP3 and PCM/ADPCM sound. Details: [video.md](video.md).

- **Decision: FFmpeg 9.1's libavformat and libavcodec, one copy for every container and video
  codec**, vendored as the subset that is compiled (`third_party/ffmpeg`, PROVENANCE), with
  four patches: 8-bit H.264 only, no log text, a macro clash with NuttX's headers, and no
  network-sized I/O buffer for the player's local files (it grew to 6.8 MB for an
  interleaved MP4 and failed the open).
  - Not the survey's recommendation (B: libavcodec with FW89's own MP4/3GP, AVI, FLV and
    MKV/WebM demuxers, about 300 KB less). libavformat brings FFmpeg's container coverage
    (fragmented MP4, edit lists, odd AVIs, MKV lacing and compressed tracks) and its
    fuzzing. Linked (EL71): **1,181 KB of flash** for FFmpeg, 17 KB for the engine, 7 KB for
    the app; **702 KB of static RAM** for FFmpeg's VLC tables (filled when a decoder first
    opens), the image at 44.9 % of the EL71's firmware region and 35.4 % of the S75's.
  - Licence: LGPL-2.1-or-later, linked statically. The image is already GPL-2.0 as a whole
    (phoneME, D61) and AGPL-3.0 with telephony (D30), both compatible with it, and its source
    is public. Nothing is configured GPL. Every part's licence is in PROVENANCE,
    THIRD_PARTY.md and About.
  - 2026-12-13. Use FFmpeg's 16-bit Microsoft Video 1 decoder for native 240 × 320 at
    25 frames/s on EL71. Direct RGB565 for this codec uses the same frame lifetime,
    display eligibility checks and UI fallback as direct VUY. Landscape files turn on
    entering full screen and portrait files stay upright. See [video.md](video.md).
  - MJPEG: FFmpeg's (TJpgDec in the image would save nothing worth a second path).
- **Sound: one demuxer, audiod decodes.** The player reads the file once; its AAC, MP3 and AMR
  packets go to audiod as a *feed* track (`AUDIOD_REQ_FEED`, [audiod.md](audiod.md), "Feeds"),
  which decodes them with the decoders music uses and plays them with its mixer, volume, EQ
  and output; PCM and ADPCM are decoded by FFmpeg in the player and fed as PCM. Opening the
  file in audiod as well would read the card twice and hold libavformat's index twice (24
  bytes a sample). Vorbis and Opus (some WebM) play without sound.
- **Clock and drops:** the sound is the clock (audiod's position, smoothed with the system
  clock), the system clock when there is none. A late decoder first skips the H.264 loop
  filter, then non-reference frames, then everything to the next key frame; a frame that is
  late when decoded is not shown. The sound is never held back for the picture.
- **Speed** (survey estimates at 208 MHz, [video.md](video.md) "Speed limits"): phone videos
  (176 x 144) and QVGA MPEG-4 play smoothly on both phones; QVGA H.264 drops frames on busy
  scenes; larger H.264 and VP8 play with many frames dropped and the sound whole. Emulator
  (test/emu/video_test.py): a 240 x 180 H.264 clip at 15 frames/s shows every frame, the
  picture 13-19 ms after the sound on the EL71 and 3-9 ms on the S75; a 480 x 360 H.264 one at
  30 frames/s shows 4-5 of its 240 frames, its sound without a gap.
- **The SDK (0.22)** gets `fw89/video.h` and `fw89_app_keep_screen_on` (no backlight or
  keypad-lock timeouts while a video plays). An incoming or outgoing call pauses the video.
- **Not done: a CPU governor request (D70).** A minimum-level client for the player needs
  `platform/cpu`, which this work didn't touch; while a video plays the CPU is rarely idle, and
  audiod already holds 52 MHz while the DSP plays the sound.

*Amended 2026-12-11 (owner): a tighter memory estimate, so that more videos open instead of
"Video too large"; the safety margin stays.* Details: [video.md](video.md), "Memory".
- **The estimate follows the stream and FFmpeg's allocations** (`services/video/src/memest.c`)
  instead of a flat count of pictures (H.264 10, MJPEG 2, others 4, each
  (w + 64) x (h + 32) x 1.5) and a 1.5 MB read-ahead for every video. H.264's pictures come
  from its SPS (extradata, or the first packets for Annex B in AVI): the DPB
  (`max_dec_frame_buffering`, else the level's limit at this size, capped by the references
  and the reorder depth FFmpeg delays), plus 3 that FFmpeg's decoder and the engine hold beyond
  it. A missing or malformed SPS counts the old 10. Each picture is FFmpeg's padded planes plus
  the per-macroblock tables (which the old estimate left out: a third more for H.264), and the
  decoders' own tables are counted (H.264's context and PPSs, 820 KB).
- **The read-ahead scales with the bit rate:** 3 s of video (384 KB to 1.5 MB) and 4 s of
  sound (64 KB to 256 KB), queued packets counted with their overhead. A/V sync, pause and seek
  are unchanged (the host and emulator tests).
- **Kept:** the 1.5 MB margin for the rest of the phone (`RESERVE`), the test allocation in the
  pieces FFmpeg allocates in, and the 2048 x 2048 limit.
- **Measured, never under:** the decoder's real peak heap on the host for 72 clips (H.264
  Baseline and Main with 1-4 references and B-frames, MPEG-4 ASP, H.263, MJPEG, VP8;
  320 x 240 to 1280 x 720) is below the estimate in every case, by 2-99 %
  (`ctest video.memory`).
- **What it opens** (the table in video.md): H.264 Baseline with one reference needs 6.1 MB
  with the margin at 640 x 480 (9.1 MB before), so it opens on the S75 with the 7.6 MB of the
  owner's logs; in the emulator, with 12.4-12.6 MB free at idle, H.264 up to 1024 x 576 and
  Baseline up to 1280 x 720 (12.2 MB) open, where the old estimate stopped at 848 x 480. A
  1920 x 1080 High clip is still refused (about 40 MB). MPEG-4, H.263 and MJPEG decoded at a
  reduced size can count a little more than before, which had left out their full-size
  tables; all of them open on both phones.
- FFmpeg is unchanged: the estimate reads its state, no patch.

*Amended 2026-12-11 (owner, round 2 from the owner's own files): "full FFmpeg", sound decoded in
the player for what audiod can't, "never get stuck", the CPU at 208 MHz while playing, and a
full screen with nothing over the picture.* Details: [video.md](video.md).
- **More of FFmpeg, integer decoders only:** HEVC (8-bit, patch 0005, `-O2`), MPEG-1/2,
  Theora; the TS, MPEG-PS and Ogg demuxers; `aac_fixed` (AAC with more than two channels),
  `ac3_fixed`, FLAC and more PCM. Opus through libopus's fixed-point decoder
  (`third_party/codecs/opus`, BSD-3-Clause) and Vorbis through audiod's Tremor, because
  FFmpeg's Opus, Vorbis and AAC decoders are floating point: 218, 105 and 113 M instructions
  per second of stereo sound under qemu-arm against 25 (libopus), 15 (`aac_fixed`) and FLAC's
  13, with about 140 M a second left on the phone. All LGPL-2.1-or-later or more permissive;
  nothing GPL. Not MP2 (230 KB of tables for MPEG-1 and DVB files). Patch 0006 limits FFmpeg's
  transforms to 8192 points, int32 (1.2 MB of static RAM otherwise); `--enable-hardcoded-tables`
  puts AAC's tables in flash. Cost: **780 KB of flash, 114 KB of static RAM**; the EL71's image
  at 50.4 % of its firmware region (45.4 % before), the S75's at 40.9 % (35.9 %).
- **2026-12-16.** Native FLAC in a video is available through the existing
  forced DSP decoder setting for comparisons. The default keeps decoding FLAC
  in the engine. In three memory-timed EL71 tests, forcing DSP decoding raised
  ARM busy time by 4 to 22 percentage points. See [video.md](video.md).
- **Sound in the player** (`services/video/src/pcm.c`): what audiod's decoders don't take is
  decoded by the engine and fed to audiod as PCM, more than two channels mixed to stereo
  (centre and surround at -3 dB, no LFE). AAC in mono and stereo, MP3 and AMR still go to
  audiod as before. A sound with no decoder plays silent on the system clock, with a toast
  *No sound: <codec>*.
- **Never stuck:** the player takes playable stereo over 5.1 and ignores cover pictures and
  further video streams; video it can't decode (10-bit HEVC included) is refused at once. Under
  load it skips non-reference frames first, then the loop filter, key frames only when they
  come at least every 2 s, jumps to a due key frame 300 ms behind, shows frames up to 120 ms
  late, and shows something at least every second with long GOPs. The file is read through
  four 32 KB windows: an MP4 without interleaving made libavformat read 2.4 MB a second.
- **CPU:** `CPU_CLIENT_VIDEO` holds the idle waits at 208 MHz while a video plays, within the
  user's cap (D70). The earlier "not done" is done.
- **Full screen** (`#`): the picture alone; the time and progress bar only while scrubbing and
  for 2 s after a seek, scrub, play or pause.
- **SDK 0.26:** `decoded` in `fw89_video_stats`; the names and probe take TS, MPEG-PS and Ogg
  Theora.
- **Measured** (emulator, `--icount shift=3`, 8 ns an instruction, near the phone's 208 MHz at
  1.5 cycles each; relative gains, not the phone's speed), 20 s of each of the owner's files: the 3GP stuck at
  0:00 plays every frame; the Opus MKV, which never opened, shows 11-14 frames a second; the
  5.1 + stereo MKV 13-18 with its stereo sound (silent before); the FLAC MKV and the FLV,
  H.264 High at 30 frames/s with 10 s between key frames, 3-4 (0.7-1.2 before), with sound;
  the HEVC MP4 (refused before) and the 640 x 480 MPEG-4 MOV (3 frames in 16 s before) 1.5-2,
  in real time with sound; the 1080p MKV is refused at once. The table is in video.md,
  "Speed".

*Amended 2026-12-11 (owner, round 3 from the real EL71, cable RAM boot): "a couple say too
large and everything else is really laggy except for Prostokvashino. Also pressing # rotates
the screen wrong way. the flv file crashed the phone".* Details: [video.md](video.md).
- **The open runs on the engine's thread.** `fw89_video_open` ran libavformat's probe on the
  UI thread (16 KB of stack); an FLV's probe opens its AAC decoder, whose VLC and transform
  tables take about 12 KB of stack, and ran 5 KB past the UI thread's stack into powerd's,
  which sits below it. The caller now only waits for the result. FW89's own stack arrays are
  256 bytes or less; the emulator checks the stacks with FLVs nested 40 deep and 60,000 key
  frames, and a 40-deep MP4.
- **Full screen turns counter-clockwise**, as the stock player
  ([hw/stock-video-rotation.md](hw/stock-video-rotation.md)).
- **Memory, for a 6 MB RAM boot; the 1.5 MB margin stays:** FFmpeg patch 0007 makes FLV's
  resync window 64 KiB (2 MB of context per FLV before); the probe reads 0.5 s and counts no
  frame rate; HEVC's pictures come from the SPS's DPB (the owner's MP4: 3.6 → 1.9 MB);
  the player no longer allocates a second picture after the open.
- **Long GOPs behind the sound show a frame every 100 ms instead of 250:** the reference
  frames are decoded anyway, and showing them costs no measurable decoding.
- **Calibration:** the emulator with `PMB887X_MEMORY_TIMING=1` (the stock firmware's Java
  benchmark: 2223 there, 2500 on the phone with Jazelle, [hw/stock-java.md](hw/stock-java.md)
  fact 11) is taken as the phone's speed, at most about 10 % slow for C code; it decodes the
  owner's files 0.85-1.4 times as fast as round 2's `--icount shift=3`. A flash boot is 4-5
  times slower there than the RAM boot (the decoders' code fetched from NOR); copying
  FFmpeg's hot code to SDRAM is left to the platform.
- **Cost:** about 2.5 KB of flash (the HEVC SPS reader, the scaler's loop), no static RAM;
  2 MB less heap for every open FLV.

*Owner, 2026-12-12:* the 1.5 MB reserve stays. HEVC after another video is to be fixed at its
cause: the GPRS allocations left between the large free blocks while a video plays.

*GPRS heap task, 2026-12-12:* the two blocks were libosmo-gprs's RLC/MAC entity (123,848 bytes,
made at the GPRS attach about 30 s after the start and kept while attached) and an uplink TBF's
RLC block store (114,688 bytes; on a receive-only boot that TBF never ends). Nearly all of both
was storage FW89 never uses, so they are made small rather than moved: an unread copy of the
assignment message in the entity, and a block store and window arrays sized for EGPRS's sequence
space, where FW89 does GPRS only (`third_party/osmocom/patches/rlcmac-dl-ass-no-copy.patch`,
`rlcmac-gprs-sns.patch`): 144 and 14,336 bytes. A pool, a fixed region or early allocation
would have kept the 240 KB of the 6 MB RAM boot reserved; the build fails if they grow back
(`third_party/osmocom/port/rlcmac_size.c`). Measurements in [video.md](video.md) "Memory".
*The owner, 2026-12-12:* EDGE is planned (telephony-plan G5). `rlcmac-gprs-sns.patch` then goes:
an EGPRS TBF needs the full 1024-entry sequence space. Size the block store per TBF instead
(GPRS's 128 entries for a GPRS TBF, EGPRS's only for an EGPRS one, about 115 KB while it lasts),
and change `rlcmac_size.c`'s limit with it, so a GPRS-only phone keeps the 14 KB store.

*Video memory task, 2026-12-12; accepted by the owner the same day ("That's ok, accept")* (the RAM-booted EL71 refused every video after the archive SDK
made the image 281 KB larger; [video.md](video.md) "Refused again in the RAM boot"): the margin
stays 1.5 MB, but it is checked as pictures check theirs (D76): free in blocks of any size while
the estimate is held, not test-allocated in 64 KB pieces. The test allocation leaves out what the
open already holds of the estimate's rest (the engine's stack, file windows and queues,
libavformat's read buffer: 237,568 bytes), which it had counted twice. With the display-path
prototype "yuv" on, the views are counted at 4 bytes a pixel.

*H.264 pacing, 2026-12-13.* The owner reported QVGA playback on the RAM-booted EL71
showing slow motion for several seconds before a jump. This supersedes the round 3 rule
that showed an arbitrarily late frame every 100 ms for long GOPs. Start dropping H.264
non-reference pictures at 20 ms late. Use measured decode time and reorder depth to
start the next key frame early. Stop presenting pictures more than 250 ms behind the
playback clock. If lag keeps growing past 300 ms, abandon the remaining prediction chain,
keep the sound and playhead advancing and restart at a key frame. On very slow material the
last timely picture can stay visible until then. See [video.md](video.md#h264-pacing).

*Video feed scheduling, 2026-12-16.* Keep 600 ms of PCM ahead of video decoding
before lowering the audio decoder priority. Exclude background feed fills from overload
busy time because a video frame can preempt one for an entire measurement window.
File playback retains 300 ms and both still start at 200 ms. See [audiod.md](audiod.md).

*H.264 read-ahead, 2026-12-16.* While skipping the loop filter, try to keep 16 video
packets queued so the existing deadline check can see approaching key frames even on silent
clips. Keep the packet and byte limits and the original two-packet minimum at other times.
No change to the presentation deadlines or to which pictures may be discarded.

*MPEG-4 recovery, 2026-12-16.* Use the same clock-based restarts for MPEG-4 Part 2
without frame reordering if consecutive pictures miss the 120 ms limit and decoding
alone takes longer than one frame period. Preserve normal MPEG-4 playback through
short stalls and retry the normal policy after a seek. For streams with reordered
pictures in MPEG-4 and MPEG-2 keep the original discard threshold but ease it after one timely picture
instead of twelve, so that skipping B-frames does not prolong a short stall.
See [video.md](video.md#speed).

*VP8 and MJPEG recovery, 2026-12-16.* Use clock-based key selection for both.
MJPEG can start at any picture, so budget one decode and keep the decoder open
across jumps. The every-frame mode still decodes all pictures.

*HEVC and delayed random access pictures, 2026-12-16.* Use clock recovery
for HEVC. For HEVC and H.264, drain a newly selected key if the measured
cost of filling the reorder buffer would consume a whole short GOP or the
500 ms lead budget. Keep the two-second key-interval limit for draining.
For H.264 with at least two reordered pictures, allow additional packets
while the estimated work fits the key deadline. Recheck after every packet.
After abandoning a prediction chain with at least one second between keys,
allow up to 850 ms of lead to restart if reordering alone needs 500 ms.
Resume only at the next key after draining. See [video.md](video.md#speed).

*Other codecs, 2026-12-16.* Apply the sustained overload rule for MPEG-4
to DivX 3, MS MPEG-4 v2, H.263, Sorenson and Theora. MPEG-1 with B-frames
uses the faster MPEG-2 recovery after a timely reference picture.

*Amended 2026-12-13 (owner).* **EL71 video uses the DIF colour matrix by default**
in debug and release builds. The owner confirmed correct colours on the phone and
approved the default. In the [EL71 hardware run](spikes/S-display-path.md#el71-hardware-2026-12-13),
CPU conversion and scaling to RGB565 took 144.753 ms per full-screen picture on
average at 208 MHz. The YUV sample mixed modes, so the speedup remains unmeasured.

- Uncovered video can go straight to the display as four-byte VUY pixels. Overlays
  and full-range pictures use RGB565. The S75 and S68 retain their RGB565 default.
  As of 2026-12-16 the playback clock counts as covering the picture only if its band
  reaches the picture. A clock entirely in the black border allows direct output
  during playback. Scrubbing and the technical overlay still use the UI.
- If the VUY memory estimate fails, the player retries the estimate for RGB565 with
  the same safety margin. If a VUY frame allocation fails during playback, it retries
  with two-byte RGB565 pixels. Either fallback keeps VUY disabled for that open.

- **Amended 2026-12-14 (owner: "Solve the AAC duplication"; of the two decoders, drop FFmpeg's):**
  `aac_fixed` is left out of FFmpeg (`tools/video/vendor_ffmpeg.py`), about 188 KB. All AAC is
  audiod's decoder (D106); a video track of more than two channels plays silent (a stereo
  track beside it still plays), and Info names no AAC profile for ADTS without a config (TS).

## D78. Java drawing and PNG decoding are native, the Java loops their reference

*Java speed task, 2026-12-11*, after the owner's S75 scored 999 on JBenchmark with FW89 and 2500
with the stock firmware; the stock's drawing is native and most of the gap
([hw/stock-java.md](hw/stock-java.md), [java.md](java.md) "Speed").

- **Decision: the MIDP pixel loops (fill, lines, glyphs, blits with transforms and alpha,
  triangles, arcs, PNG unfiltering) are C natives in javad** (services/java/src/gfx.c), called
  through `fw89.midp.Native`; the Java classes keep the clipping, translation and argument
  checks around them.
- **The Java loops stay as the reference:** the host twin (test/host/java/fw89/midp/Native.java)
  is the code they replaced, and bench.jar's scene must hash the same on the phone as on the
  JDK (test/emu/java_bench.py, `check.sh`). A change to a native changes the twin with it.
- **PNG:** lodepng's zlib inflates, C unfilters; the Java inflater stays the fallback for what
  the native refuses.
- **Not taken now:** Jazelle (needs an upward Java stack and the phone to test, the emulator
  has none: emu-gaps/2026-12-11-no-jazelle.md) and the dynamic compiler.
- **Amended (D80, Java speed round 2):** the dynamic compiler is on.

## D79. The text and hex viewer: files of no known type, laid out a screen at a time

*Owner, 2026-12-11: "For files that are unknown type implement a viewer that tries to read them
as text, but if text parsing fails, falls back to hex with text on the side".* The screens:
[ui/README.md](ui/README.md), "Viewer".

- **Decision: one app, `apps/viewer`, that Files opens for every file no other app takes** (the
  "No viewer in v1" toast is gone), and for any file with *Open as text* or *Open as hex* in
  Files' options. Known types keep their apps.
- **Text or hex from the first 4 KB:** a BOM (UTF-8, UTF-16LE, UTF-16BE) decides; then a NUL
  means binary; well-formed UTF-8 (a sequence cut by the sample's end counts) is UTF-8 with at
  most one control byte in 64 (other than tab, CR, LF, FF); anything else is Windows-1251 only
  with no control byte at all, since Russian files are the common 8-bit text on these phones.
  The rest opens as hex. The encoding can be changed by hand (Auto, UTF-8, Windows-1251,
  UTF-16); the options sheet's title names the one in use.
- **Never the whole file:** the viewer keeps an 8 KB window of the file and lays out only the
  lines on the screen. To find lines going back without reading from the start, a line never
  runs past an *active anchor*: anchors are the first character boundary at or after every 2 KB
  of the file, and one is active when the 2 KB before it hold no line end. A line start is then
  always found from at most 4 KB before it, and the lines come out the same going back as going
  forward (test/host/apps/test_tv.c checks this on every encoding, past anchors, and that short
  lines are never cut). The price: text with no line end for more than 2 KB (a one-line JSON, a
  book with a paragraph per line) is cut every 2 KB besides its wraps. Memory: about 11 KB of
  heap for any file size. Measured on the EL71 in the emulator (debug image): a 6.2 MB log
  opens in 70 ms, a page takes 20-30 ms, *Go to end* 50 ms.
- **Hex rows** are the offset, the bytes and their ASCII, in `FW89_TEXT_MONO`, the caption's
  font with every glyph centred in a cell as wide as its `0` (no new font). The bytes per row are
  the most of 16, 8, 4, 2, 1 that fit: 4 on both phones. Eight on the EL71 would need cells of
  5.7 px at most; the caption's `0` is 7 px (Noto Sans 13 px).
  Owner, 2026-12-11, asked whether to add a monospace font for 8 on the EL71: "No".
- **SDK 0.29:** `FW89_TEXT_MONO`, `fw89_text_width`, `fw89_text_line`, `fw89_panel_area`, and
  `fw89_title_pill` outside build changes the pill in place.
- **Flash:** about 10 KB (the app 8.7 KB in the EL71 debug image, the UI's additions and the
  strings).

## D80. Java: the VM's dynamic compiler on, code made executable through hal_code_sync

*Java speed task, round 2, 2026-12-11*, after D78; the measurements are in
[java.md](java.md) "The dynamic compiler" and "Jazelle". **Owner-confirmed on 2026-12-11**: the
compiler on by default, CSE off, methods with monitors interpreted, the MIDlet heap's reserve
anywhere in free memory, and Jazelle kept as a probe until the phone's results are in.

- **Decision: phoneME's dynamic compiler is built and on** (`ENABLE_COMPILER=true`), with its
  code cache inside the Java heap (`CompilerAreaPercentage` 20). The emulator's CPU
  microbenchmark is 3.9 times faster on the S75 (7.5 times in memory timing); JBenchmark goes
  10596 to 14098.
- **Code written as data is made executable by the hal:** `hal_code_sync()` (hal/os.h; D-cache
  clean and I-cache invalidate by line, then a write-buffer drain), reached by services through
  `cache_code_sync()` (platform/cache.h, internal, not in the SDK), called by
  `javacall_os_flush_icache()`. The CP15 code stays in the chip port (pmb887x_cache.c), in C:
  NuttX's cache helpers return with `mov pc, lr`, unsafe for Thumb callers.
- **Without CSE** (`ENABLE_CSE=false`): it miscompiled something in two corpus games, and the
  benchmarks don't miss it. **The VM's C++ keeps its NULL tests of `this`**
  (`-fno-delete-null-pointer-checks`).
- **Methods with monitors stay interpreted** (patch 0013): compiled, they now and then left
  a frame whose monitor block the interpreter walked to the end of memory (a phone crash);
  the cause in the compiler was not found. An arraycopy at a constant position is compiled
  with `add_imm()` (patch 0012).
- **A way back per phone:** `/data/apps/java/nojit` turns the compiler off for the next runs.
- **A MIDlet's heap needs one block; its reserve needs only free memory**
  (`java_midp_heap_bytes()`): a long-lived block allocated during a run must not shrink the
  next MIDlet's heap.
- **Jazelle stays a probe** (`fw89 java jazelle probe|run`, debug console; hal/jazelle.h,
  platform/jazelle.h, internal): it reads the Jazelle registers and runs bytecodes through
  `BXJ` with every exit back to the console. A back end (java.md "Jazelle": phoneME's
  `ENABLE_JAZELLE` path, whose ARM code is not open) waits for the owner's results on the phone.
  **Amended by D82:** the probe ran bytecode on the S75; the back end exists, off by default.
- **Not taken:** the VM's product build (no speed; it loses the trace file and the VM's
  messages), interpreter placement in SRAM/TCM and EBU timing (the compiler makes the
  interpreter matter less, and the emulator's memory model can't judge them:
  emu-gaps/2026-12-11-fetch-span-indirect-jumps.md).

## D81. M3G: FW89's own, the scene in Java, vertices and pixels in C

*M3G task, 2026-12-11*, after the assessment in [java.md](java.md) "M3G" and the owner's go
ahead; confirmed by the owner on 2026-12-12.

- **Decision: FW89 writes its own M3G 1.1 (MIT) from the JSR-184 specification**, the
  rasteriser included. No permissive M3G exists; TinyGL and PortableGL would have brought an
  OpenGL state machine to adapt for less than the rasteriser M3G needs (its own compositing,
  texture functions, sprites and backgrounds). Nothing third-party is added.
- **The scene graph, animation, picking and the `Loader` are Java** (`midp20.jar`); the work
  per vertex and per pixel (transform, lighting, fog, texture coordinates, morphing,
  skinning, clipping, rasterising) is C behind `fw89.m3g.Render`'s natives. Each draw hands
  over the arrays as they are and one int and one float array of state.
- **Fixed point in C, float in the API:** each matrix with one shift for all its elements,
  64-bit sums, a common scale for the clip coordinates; Q16 colours, 16-bit depth,
  texture coordinates in 256ths of a texel. The frames are bit-identical on the JDK (the same
  C behind JNI) and on every phone, which is how the tests judge them.
- **All memory is the MIDlet's Java heap:** depth buffer, scratch, images. Nothing is
  allocated in C, so a MIDlet's end frees it all.
- **The natives trust nothing:** every array's class and length, index and rectangle is
  checked before C reads it; a call that does not fit does nothing.
- **The natives are found through `m3g_lookup_native()`**, asked by midp.c's lookup for names
  it does not know: M3G keeps to its own files.
- **Sine, cosine and tangent are M3G's own, in float**: the VM's are wrong on FW89
  ([java.md](java.md) "M3G"); the VM's fix is separate.
- **Not taken:** mipmaps (`getProperties` says none; `FILTER_BASE_LEVEL` and the levels'
  filters fall back to the base level), antialiasing and dithering (hints ignored, as the
  specification allows), a second rasteriser for 16-bit targets.

*Owner, 2026-12-12:* confirmed. The licences of the alternatives are in
[java.md](java.md) "M3G", "Licences".

## D82. Java: a Jazelle DBX back end for the interpreter, off until the phone has run it

*Jazelle back end task, 2026-12-11*, after D80 and the owner's probe on the S75
([hw/stock-java.md](hw/stock-java.md) fact 15); the design is in [java.md](java.md) "Jazelle".

- **Decision: phoneME's interpreter is built as one Jazelle can run** (patch 0014,
  `ENABLE_FW89_JAZELLE`): an upward Java stack, the 1 KiB-aligned padded dispatch table, `BXJ`
  dispatch, operands in Java order, no TOS caching, I-cache flushes after bytecode rewrites
  and heap compaction. With JMCR.JE clear `BXJ` is the old dispatch, so the same image runs
  with and without Jazelle, and in the emulator. The compiler stays on and keeps the hot code.
- **Frames stay the interpreter's:** Jazelle only runs bytecodes that touch the operand
  stack, locals and arrays; every invoke, return, field access and anything that can reach
  the VM's C++ is a software handler entered with the stack in memory. Nothing walks a frame
  the hardware made, so GC, exceptions and the compiler are unchanged.
- **FW89's own handlers** (hal/src/jazelle, hal/jazelle_vm.h) at table + 0x400: null and
  bounds to phoneME's throwers, the stock's configuration on a configuration-invalid call, JE
  clear continues in software, the rest is the VM's fatal error. Each puts the hardware's
  cached stack into memory the stock's way first.
- **Nothing masks interrupts while `BXJ` runs.** NuttX's exception return restores the J bit.
  The VM's tick clears JE so that its thread leaves Jazelle and sees the tick at the next
  branch; the slice loop sets it again. One Jazelle user, CP14 untouched by NuttX: the
  configuration stays valid across thread switches, + 0x410 answers if not.
- **Off by default:** `/data/apps/java/jazelle` turns it on for the next runs, `/data/apps/java/nojazelle`
  off whatever else; `fw89 java jazelle on|off|status` on the debug console. The default
  changes only after the owner's phone results (tmp/NEXT-java-jazelle2.txt in the task's
  worktree): the experiments (`fw89 java jazelle tests|scan|preempt|selftest`) and bench.jar
  and JBenchmark with it on and off.
- **Costs:** the interpreter without TOS caching (measured in java.md "Jazelle", Costs), the
  image 14.6 KiB smaller.
- **Amended 2026-12-12:** the empty Java stack (`ENABLE_FULL_STACK` 0) broke the interpreter
  alone: `newarray`'s slow case wrote over the frame's stack bottom pointer and collections
  crashed (java.md "Jazelle", patch 0017). Fixed in phoneME, the decision stands; the
  interpreter-only run is a check.sh test (`java-nojit`).
- **Not taken:** compiled code under Jazelle (the compiler's code is ARM; nothing to gain),
  Jazelle for the cross ROM generator (its C interpreter cannot run an upward stack, and the
  ROM holds no compiled code), the c4 words of the stock's configuration (unknown meaning;
  the probe ran without them).

## D83. Flash images run the hot code from SDRAM; every build checks for stack overflows

*Flash-boot speed and stack guard task, 2026-12-12*, after D77, D80 and D82; the measurements are in
[video.md](video.md) "Speed" and [java.md](java.md) "Speed". **Accepted by the owner on 2026-12-12**
("keep it for now"): it gives up about 1.1 MB of a flash boot's heap, which the architecture's memory map kept.

- **Decision: a flash image copies its hot code to SDRAM at boot.** `ld.script`'s
  `.sdram_text` (run address 0xA8000000, load address in flash; RAM-boot images keep
  everything in `.text`) holds what PC sampling during video, sound and Java shows hot: FFmpeg's
  H.264, HEVC, MPEG-4/H.263, IDCT/qpel/hpel and FLAC objects, `libfw89_video`, `libfw89_audiod`
  and its codecs (pvmp3, pvaac, Tremor, dr_flac, libopus, speexdsp), phoneME's interpreter loop
  (`Interpreter_arm.o`, `HotRoutines1.o`) and `libfw89_javad`, the DSP PCM path, IRQ entry,
  semaphores, `memcpy`/`memmove` and soft-float doubles. `fw89_os_start()` copies it before
  `.data`, then cleans the D-cache and invalidates the I-cache over it by line
  (`pmb887x_code_sync()`); nothing in it runs before (checked over the early boot's call graph).
  It is a list of archive members, not code annotations: the Java VM's and FFmpeg's sources are
  untouched.
- **Cost:** 962-969 KiB of SDRAM (release 985,600 bytes on the EL71, 985,664 on the S75; debug
  992,000; 1,023,648 since D81's M3G renderer joined `libfw89_javad`), 6 KiB more flash for veneers. The idle heap on a debug flash boot: EL71 13,183,904
  to 12,064,488 bytes free, S75 12,928,456 to 11,884,520.
- **Gain in the emulator's memory timing:** 5-15 % in video (MVI 5.8 to 6.1-6.3 shown/s, Aloe
  Vera 2.6-2.8 to 3.0-3.1, the 3GP's load 79 to 76 %), MP3 decode 4-5 %, `java_bench.py` 11 %
  on the S75, JBenchmark unchanged. The RAM boot is no faster than this: round 3's
  "4-5 times slower" for flash boots was measured in host time and doesn't reproduce on the
  phone's clock. The model charges a NOR line only about 1.3 times an SDRAM line, so the
  phone's gain could be larger. Only a flash boot on the phone, before and after, can tell.
- **One section, not per-subsystem overlays:** overlays would save SDRAM only while no video
  or MIDlet runs, need a loader and a reload on every switch, and the heap a video needs is the
  same either way.
- **Every build checks stacks:** NuttX patch 0008 lets `CONFIG_STACKCHECK_MARGIN` work with
  `CONFIG_STACK_COLORATION` alone and calls `up_stack_overflow()`, which prints
  `PANIC stack overflow: <thread> pid <n> stack <bottom>-<top> sp <sp>` and stops the phone.
  Release builds check 64 bytes, debug 256. The cost is a 64-byte compare at each context
  switch and the colouring of each new stack. `fw89 stack overflow` (debug console) and
  `test/emu/stack_guard_test.py` test it.
- **Not taken:** an MMU guard page under each stack catches an overflow at the faulting store, even one that
  skips the margin. It needs 4 KiB pages over the heap (TLB misses on every heap access, a
  second-level table), stacks aligned to 4 KiB (up to 4-8 KiB lost a thread) and a NuttX
  allocator patch. A large local array that skips the margin without writing it is still
  missed.

*Owner, 2026-12-12:* kept for now; release builds keep the 64-byte stack check. For the future
the owner wants a scheme that swaps hot code in and out of SDRAM considered (the per-subsystem
overlays under "Not taken" above), so a flash boot need not give up the whole 1 MB at once.


## D84. One image per screen size; the phone is detected at start

*Owner, 2026-12-12: "I also want to detect the phone based on hardware id and ship just 2 variants
for Siemens phones: 132x176 and 320x240 … I want to support SGOLD phones too in the future"*, then
"Yes go ahead" to the plan below. Amends D66 ("one image per board").

- **Two images for the Siemens SGOLD2 phones, by screen:** 132x176 (S75, S68, and later phones of
  that size) and 240x320 (EL71 and later ones). Each has every feature (D66 otherwise stands) and
  the drivers of every phone in its group. Release and debug, flash and RAM-boot forms as now.
- **The board is a table, chosen at start:** `boards/<b>.toml` is compiled into const board
  descriptors inside the image instead of a per-board `board.h`; compile-time `FW89_BOARD_*`
  switches become run-time checks on the descriptor.
- **Detection, read-only, before any board-specific write** ([hw/boot-handover.md](hw/boot-handover.md)
  facts 22–25, 43–45): 1. `SCU_CHIPID` (SGOLD or SGOLD2); 2. the flash chips by CFI on chip selects
  0, 2 and 3 (maker, device, block sizes), as the bsp's flasher89 does; 3. the HW_DET straps, read
  the stock's way with the chip family's numbering; 4. the bootcore's name and version in flash,
  and if needed the stock firmware's model string. All of them must match exactly one descriptor;
  otherwise FW89 prints what it found and stops, as the stock stops on "Invalid HW". The PMIC
  watchdog is served from the first instructions as now (PM_WADOG on DSPOUT1 in every Siemens base).
- **Stock data moves to install time:** the image carries no phone's stock data. What the build
  copies from the owner's fullflash today (the DSP stream, the flash layout's kept regions) is
  added per phone by the install step (`tools/fw89.py flash`, the kit, the card-boot packages),
  or found by the firmware in the phone's own flash at run time. Install packages stay per phone.
- **SGOLD (x65, PMB8875):** S66 uses the same detection approach and a separate installed
  executable for its 8 MiB RAM and chip-specific startup (D92, D93).
- **First step:** the S75 and the S68 share one 132x176 image; the EL71 image follows.

*Amended 2026-12-12 (coordinator), the first step as built:*
- **Images:** `boards/images.toml` lists them: `sgold2-132x176` (header id `132x176`) with the S75
  and the S68, and `el71` with the EL71 alone. `tools/fw89.py build --board sgold2-132x176`, or
  `--board s75`/`s68`, builds the shared image once and gives each phone its view of it in
  `build/<phone>[-debug]/` ([development.md](development.md#building-fw89)). Its header names the
  image, has hardware ID 0 and lists only the regions every phone of it shares (fw, stock,
  crashlog, apps), so `fw89img build-flash` takes it with either phone's map.
- **Descriptors:** boardgen writes one `struct fw89_board` per board of the image; `fw89_board()`
  returns the one the start picked, from `hal/` upward (`hal/` stays OS-agnostic). What is fixed
  at compile time must be the same on every board of an image, or boardgen refuses it: the CPU,
  RAM size, panel size (the UI's density), backlight, PMIC and its address, flash base and size,
  the fw, stock, crashlog and apps regions, a GPIO name's pin. `FW89_IMAGE_HAS_<PHONE>` leaves out
  the code of phones an image doesn't carry; the HAL test images and host tests are one-board
  images and use it for their compile-time choices. The stock's PMIC values per PMIC type, and
  which types a board's stock accepts, are descriptor data too (`[[pmic.stock]]`,
  `hal/src/pmic/pmic_type.c`).
- **Detection** (`hal/src/board/board_detect.c`, before the clocks and EBU set-up, with the PMIC
  watchdog served): `SCU_CHIPID`; the dies' IDs and CFI sizes on CS0, CS2 and CS3, from SRAM,
  each window saved and restored, CS3 only when CS2 answers, as the stock probes; the straps
  (400 + straps on the SGOLD2); the bootcore's name and version at the SGOLD2 and ELKA places.
  Each board lists the die sets it accepts (`[detect] flash`). The matcher
  (`hal/src/board/board_match.c`) is pure and host-tested; no match or several print
  `FW89 <image>: Invalid HW: …; switching the phone off` and switch off. The S75's Intel and
  Spansion pairs, the S68's ST die and the EL71's ST and Intel dies are listed; the stock model
  string is not needed so far (the straps tell the S68 from the EL71).
- **Kept per phone:** NuttX's NSH image, the bare-metal image and the RAM-boot payloads (install
  packages), and every install step. The image holds no stock data: `fw89.py flash` and the kit
  put each phone's own in at install, as before. The per-phone builds keep their board data out
  of the phone's view (`build/<phone>/gen-bare/` for the bare-metal and HAL test images; NSH and
  RAM builds have out directories of their own), so building them never changes the view's
  `gen/` (found by check.sh: a HAL test build had replaced the view's flashmap).

*Amended 2026-12-13 for the E71 emulator and embedded audio.*

The three installed images are `sgold-132x176` for S66, `sgold2-132x176` for S75 and S68,
and `sgold2-240x320` for EL71 and E71. The latter carries the header ID `240x320`.
The boards have the same installed layout. Boot selects the display, keypad and audio
settings using the detected board. A complete emulator flash still needs its own
model's bootcore, EEPROM and flash map. Hardware validation for E71 remains open.

With a configured donor the build embeds verified audio resources for that phone in
the installed image. These may travel in the generated kits and stay outside version
control. *D124:* every phone of an image needs its donor; the build fails without one, and the
image never reads the resources from the phone.
The bootcore and EEPROM always come from the destination phone.

### D84 amendment, 2026-12-16, S75 flash boot

Select the S75 flash timings using both probed dies before switching clocks.
Require CFI 0002 and extended ID 2230 on both 0001:227E parts. The installed
image sets volatile burst mode on each S29WS256N from SRAM and uses CS6 for
commands to the second die. RAM boot keeps asynchronous access. The write
policy for FFS remains unchanged. See [stock evidence](hw/s75-flash-boot.md).

On S68, select the same Intel pair timings as S75 for the probed
0089:880D and 0089:881C pair on installed boot. The single ST die and
the RAM boot retain their existing profiles ([S68 evidence](hw/board-s68.md)).

### D84 amendment, 2026-12-16, accept every board the stock accepts

*Owner, 2026-12-16: "I want to support every board supported by stock on every supported
phone."* What a board accepts comes from the phone's stock, read by a tool over the owner's
dumps ([stock-analysis.md](stock-analysis.md)), not from one emulator profile or one handset.

- **SGOLD:** the straps are read after the stock's pin setup on every build, flash and RAM boot.
  A board matches on chip, flash, bootcore, the model at A0000210 and the mobile type
  (`straps & 0x1F`) its stock requires; bits 5-7 (RF, band, step-up) vary between revisions and
  are not compared. CX70's stock has no check, so any type is accepted with its model
  ([hw/sgold-hwid.md](hw/sgold-hwid.md)). Replaces the exact strap byte per phone.
- **Checked against the stocks:** `tools/re/stock_hwid.py --check` fails when boardgen's table
  and a stock disagree; it runs as a host test when `FW89_STOCK_DUMPS` is set.
- **Flash chips** (owner, 2026-12-16: "FW89 should work with all supported chips from all the
  phones, it should be friendly to hardware modifications as long as it can support hardware"):
  a board names die layouts, not chips: `* 64M` or `* 32M` + `* 32M` on the SGOLD2, `* 32M`
  (`* 32M` + `* 32M` on the SK65) on the SGOLD. Any die whose CFI command set FW89's driver
  programs (0001, 0200, 0002) fits, so every chip of every supported stock's table in a layout
  the phone maps, and mods from another phone's list. The EBU timings follow the dies, from the
  stocks' facts ([hw/flash-chips.md](hw/flash-chips.md) facts 5-8, `hal_board_flash_timing()`),
  not the phone; the S68's own burst values stay with the S68. Replaces the exact pairs
  (S75 0001:227E with 2230, the S68 Intel pair case, the EL71/E71 IDs, the SGOLD 880D).
  `tools/re/stock_flash.py --check` fails when a board refuses a chip of its stock's table.
  - *Owner, 2026-12-17: "yes" (both points below).* A die outside the stocks' timing facts (another ID, or a known
    one in another position) is accepted when its command set and size fit and runs on the
    slowest asynchronous timing, CS0/CS2 BUSCON 80520637, BUSAP FFFFFFFF, no burst: slower
    code fetch, but no read configuration a chip might not have. A die larger than the phone's
    map, a die on CS3 and command set 0003 (the W18 parts of the SGOLD layout A table) are
    refused, as before.
  - `/data` is kept only on dies FW89 can write while running from the flash: a data block
    may not share a read-while-write partition with the fw and apps regions. A die without
    partitions under the code starts without `/data` (doc/hw/flash-chips.md fact 11).
- **Backlight:** the switch that starts VBOOST (the PMIC's LED2 to an external step-up, or the
  PMIC's own VBOOST_EN), the interlock and the pins on VBOOST are board data (`[light]`, R65
  boards); hal/light and the SGOLD light driver have both paths and pick by the detected board,
  never by the phone's name. Every SGOLD board uses the stock's sequence with VBOOST_EN in every
  build ([hw/backlight.md](hw/backlight.md)). `tools/re/stock_light.py --check` compares with
  each stock's own run.

## D85. Audio routing runs the stock's audio script for now; FW89's own routing replaces it later

*Owner, 2026-12-12, on [S-audio-scripts](spikes/S-audio-scripts.md): "Let's do it with a plan to
replace with our own code later".* An exception under D1, like the DSP stream (D12).

- **Now:** FW89's own interpreter (MIT, written from [hw/audio-scripts.md](hw/audio-scripts.md))
  runs the phone's stock audio script. The script is taken from the owner's fullflash, checked
  against known hashes, never committed, and placed per phone at install time (D84). Playback,
  MIDI and volume make routing requests; the personality graphs and route.c tables go once the
  emulator acceptance passes. The call scenarios come with voice calls.
- **Later, the replacement:** FW89's own routing description (its own format and code, MIT) for
  the scenarios FW89 uses, written from the facts. The hardware values in it are facts (D38).
  The stock script then stays only as a test oracle: `tools/audio_scripts.py` simulates each
  scenario from the owner's fullflash and the tests require FW89's own routing to give the same
  PMIC writes and DSP commands. When that passes for every scenario FW89 uses, the script leaves
  the install packages. Tracked as task T4.6c in the roadmap.

*How "Now" was done (T4.6b, 2026-12-12):*
- **Delivery:** stock-region entry type 4, copied by fw89img like the DSP stream: at the board's
  `[audio] script` address or found by the header's format words, accepted only by SHA-256 over
  its listed length (EL71v45, S75v40, S75v47, S68v52 and the owner's S68v31). The blob guard
  lists the five hashes. *Extended 2026-12-12 (owner: "explore the fullflashes … for other
  versions"):* the stock versions of the owner's collection with the same interpreter, EL71 v12,
  v22, v31, v41; S75 v31, v32, v35, v42, v52; S68 v38, v47 (11 distinct scripts in all;
  [hw/firmware-versions.md](hw/firmware-versions.md)). A RAM boot finds it in the stock firmware the same way. *Amended
  2026-12-12, accepted by the owner the same day ("D85: accept")* (the owner's EL71 logged `no accepted routing script (-2)`: a vkp patch can change
  bytes inside the script, firmware-versions.md fact 9): the RAM-boot payload, an install package,
  also carries the accepted script of the build's base fullflash, used only when the phone's
  firmware has none (doc/ramboot.md). The script is
  per phone: fw89img writes the flashed phone's own script into that phone's stock region, and
  the firmware takes the accepted hashes from the detected board's descriptor
  (`fw89_board()->audio_script_*`, D84), so the shared S75+S68 image carries no script and no
  per-phone choice at compile time. *Amended by D124 (2026-12-18): each phone's script is bundled
  into the image and RAM payload at build time (hashes checked there), one per phone of a shared
  image; the stock region, the RAM boot's firmware search, the payload placeholder and the
  run-time hash check are gone.*
- **Interpreter:** `platform/audio/route_script.c`, cross-tested against the oracle on synthetic
  scripts and about 600 scenario sequences per phone. The ASP rule and the bit 2 vote were read
  from the stock code (audio-scripts.md facts 16 and 51); the external amplifier client is
  answered at once (fact 52).
- **Wiring:** `platform/dsp/routing.c` turns the PCM player's and the synth's start, volume step
  and stop into requests. The PMIC has one owner: the script's writes go through
  `hal_pmic_script_write()`. A volume step's wait suspends the request instead of blocking the
  player (architecture.md, "Audio routing").
- **Acceptance:** test/emu/audio_route_test.py on el71, s75 and s68: every traced PMIC write and
  DSP command matched. Then route.c's gain tables, the personality graphs and the fixed
  hal_pmic_audio sequences were removed. The only value that changed is the S75 headset curve,
  now the S75 script's (audio-scripts.md, "FW89").

## D86. The SCCU sleep as the stock does it: a new idle level, entered only with a frame count from every client (proposed)

*Proposed by T4.3c, 2026-12-12, implementing the brief ([tasks/T4.3c-sccu-deep-sleep.md](tasks/T4.3c-sccu-deep-sleep.md));
not accepted yet. Facts: [hw/clocks.md](hw/clocks.md), "SCCU sleep", facts 27–37. **Nothing of
it is built:** in the emulator the GSM timer runs on during the sleep
([emu-gaps/2026-12-12-gsm-timer-runs-during-sccu-sleep.md](emu-gaps/README.md#fixed-upstream)),
so the camped case can't be accepted, and the work stops there (D13).*

- **A new idle level beside D70's,** below 6.5 MHz: `hal_clock_wait()`'s caller (platform/cpu)
  asks for it only when the policy allows the 6.5 MHz level, no DMA channel runs, and every
  client announces at least 8 frames to its next event (fact 29). The sleep is one HAL call,
  `hal_sccu_sleep(frames)` (hal/, from SRAM like D70's wait), that runs fact 31's and 33's
  sequence step for step with the stock's values and returns the frames slept (TDMOUT + 1) and
  how it ended (the full count, an early wake with SLPSTP, or abandoned after 10 000 polls).
  The one-time set-up (fact 34: HWWAKEUP, SPCR, WAIT, the wake interrupt) is the stock's, per
  phone (the S75's HWWAKEUP 0x00011700) at run time through `fw89_board_is()` (D84), as are the
  EL71's D-cache steps (fact 31).
- **Aligned to the frame, as the stock:** layer 1's mid-frame interrupt (TPU INT1) off, one
  6.5 MHz wait, and the sleep only if that wait ended on the frame interrupt, which is then
  consumed (fact 29). Every client is told the frames slept plus that frame.
- **Three clients, the stock's:** the PMIC watchdog (serve now if 450 ms have passed, never sleep
  past the next due toggle; the watchdog thread's 500 ms lease renewal is a NuttX timer, so it
  limits the sleeps through the OS client, to about 108 frames),
  the OS (the time to the next NuttX timer, minus 2 frames: os/ answers it, so NuttX stays in
  os/), and layer 1 (platform/gsm-l1: the frames to its next scheduled receive, minus 2; on the
  wake-up its frame number advances by the frames, fact 30). Layer 1 also allows or forbids the
  sleep as the stock's bit 30 does: nothing while it has a dedicated, packet or sync job.
- **The tick stopped across the sleep;** the reference measurement (fact 28) started when layer 1
  first allows a sleep and checked as the stock's mode 2.
- **Debug console:** `fw89 cpu-info` gets a `level=sccu` line: sleeps, frames, time, early wakes,
  abandoned sleeps, the shortest and longest sleep (the brief's item 3).
- **Open for the owner:**
  1. *The tick:* NuttX's tickless mode (`CONFIG_SCHED_TICKLESS`, GPTU0 as a one-shot, time
     from the STM as now) or the periodic tick kept and suppressed while the SCCU sleeps
     (os/ re-arms GPTU0 and adds the missed ticks). Tickless is the cleaner fit and changes
     every timer's behaviour; the suppressed tick is a smaller change.
     *Owner, 2026-12-12: the periodic tick kept and paused across each sleep, as the stock does
     (the next OS timer gives the "NUS-Tick" client's frame count; os/ catches the clock up after
     the sleep).*
  2. *Time across the sleep:* the stock behaves as if the STM stops while the oscillator is off
     (fact 30, the watchdog client). FW89's time follows the STM (D47). If the STM stops on the
     phone, os/ has to add frames × 4615 µs (or the SCCU's 32 kHz count) to the clock after each
     sleep; if it doesn't, adding would double the time. The emulator can't tell (its STM never
     stops); a hardware check decides it (the measurement instructions in the T4.3c report).
  3. *The watchdog period while sleeping:* FW89 serves every 1 s and renews its lease every
     500 ms (watchdog.md), the stock serves every 2.2 s. The 500 ms renewal caps a sleep at about
     108 frames, still more than the 102-frame paging period, so nothing is lost while camped;
     only an idle phone without a cell would sleep longer with the stock's periods.

## D87. Documents in Files (proposed)

Files opens PDFs and archives in a hidden app, following the existing viewer convention.
The phone's narrow screen and limited memory favour reflowing PDF text with the UI fonts
and fitting single JPEG scans to the panel. The reader indexes a bounded file and decodes
the current page on demand. It uses the existing SDK inflate and picture calls.

Archive work runs off the UI thread. SDK 0.36 exposes listing, extraction and ZIP creation.
A single service uses a subset of libarchive with zlib, Zstandard and bzip2. It writes
regular files itself so it can limit output, refuse links and require a new destination.
The user picks the parent folder independently of the source drive so a read-only memory
card can supply an archive for extraction to the phone.
See [Documents](ui/README.md#documents) for controls, limits and tests.

## D88. Java displays a single ARGB8888 frame

*2026-12-13. The owner chose option (b) of [the display spike](spikes/S-display-path.md).
The owner approved the shared frame and its release on 2026-12-13.
The debug switch defaults remain proposed. See [Java display](java-display.md).*

- The VM copies its changed pixels into one screen-sized ARGB8888 buffer in javad. The Java
  app uses a frame element (SDK 0.37). Only the UI thread sends to the display.
- For unobscured rows the DIF converts directly. Otherwise LVGL reads the same buffer as
  XRGB8888 and composites the UI. Both ignore alpha. A UI hold prevents the VM overwriting
  pixels until a send or refresh finishes. A second buffer would cost another 300 KiB on EL71.
- Free the frame once the VM has finished and its last viewer has closed. A second buffer is
  acceptable while Java runs if released afterward. The current implementation uses one.
- Keep full-frame updates by default. Debug builds can restrict updates to the changed area
  with `area` or force composition with `javalvgl`.

## D89. Paging optional RAM-boot libraries from fw89.img on the card (partly accepted)

*Owner, 2026-12-12: in the RAM-boot image, "stop keeping all code in RAM: load read-only pages on
demand from fw89.img on the memory card, so the RAM they occupy becomes free heap." Proposed by
the demand-paging task. Design, risks and measurements:
[spikes/S-demand-paging.md](spikes/S-demand-paging.md).*

- **What is paged:** the code and read-only data of FFmpeg, the Java VM (with its ROM image and
  javad), `/rom`'s MIDP classes, the UI's fonts and images, the audio codecs, Mbed TLS and its
  root certificates, the picture decoders and About's licence texts: one output section linked
  at 0xA9000000, loaded after `.data`. Everything else is locked in RAM: NuttX, the vectors and
  abort handler, hal and platform (the card, DMA, display flush, PCM, layer 1, TPU, watchdog),
  every service and app, LVGL, the GSM stack, libc. Writable data and `.bss` are never paged.
  A list in `ld.script`, as D83's.
- **When:** RAM-boot images only, and only once storaged has mounted a card whose `/card/fw89.img`
  is the running payload (size and first 256 bytes, which hold the payload's SHA-256), and three
  of its pages read through the raw card path match. Until then, and for good without such a
  card (cable boots, the S68), every page stays resident and the console says why. The same
  image works both ways; no build variant (D66).
- **How:** FW89's own pager in the chip port (NuttX's legacy paging doesn't fit, the spike says
  why): faults from thread context only (an interrupt-context fault stops the phone with a
  `PANIC paging:` line, in either state), a bounded pool of 4 KiB frames with CLOCK replacement,
  fills by a pager thread with raw block reads of the file's sectors (recorded once through a new
  FAT ioctl, NuttX patch 0009), each page checked against its CRC-32. `fw89 paging` prints the
  counters.
- **The card while paging:** `fw89.img` is held open and pinned: it can't be opened for writing,
  written or truncated (`EBUSY`); deleting it keeps its clusters until FW89 stops. Removing the
  card is fatal at the next fill (`PANIC paging: … can't be loaded`), said on the console when
  it happens. FW89 has no USB mass storage.
- **Emulator results, 2026-12-13.** With a 1 MiB pool, idle free heap increased by 4,288,544
  bytes on EL71 and 3,615,712 bytes on S75. Both booted with zero card fills after the initial
  copy. The S68 stayed resident. On EL71 a redraw after card removal can require a glyph
  immediately, so there may be no time for reinsertion.
- **Owner approval, 2026-12-13.** “Keep the current 1 MiB pool and stop safely when a required page is unavailable”.
  This confirms the default `CONFIG_FW89_PAGING_POOL_KB=1024` and stopping on a failed fill,
  including a fill needed while the card is absent.
- **Still proposed.** All other policy points, including whether to expose pool size as a
  setting and the write and deletion rules for `fw89.img`, remain open.

## D90. SieGSM owns GSM and SIM protocol code and their tests

The GSM layer 1, the SIM protocol, their device-specific HAL drivers, the L1CTL bridge,
the Osmocom port and its tests now live in the sibling SieGSM repository. FW89 pins a
revision at `third_party/siegsm` and supplies the NuttX build, board descriptions,
shared DSP and power services, calibration storage, configuration, transmission
policy and IPC. The SDK and application interfaces stay unchanged.

The same sources run in the HAL harness and the firmware. Linux builds can exercise
the portable protocol and network tests independently. Board and UI acceptance
tests still use FW89's emulator tooling and reference images. Keeping upstream
sources outside both repositories preserves the existing revision and checksum
checks. The license and upstream inventory travel with the module. Paths such as
`platform/gsm-l1/`, `platform/sim/` and `third_party/osmocom/` in earlier decisions are now under
`third_party/siegsm/`.

## D91. audiod owns connected handset audio

Init supplies audiod with a call-state query when telephony is built. While connected,
audiod stops playback, clears pending media and refuses new audio requests. Its output
thread releases PCM or MIDI before opening the handset route and closes that route
before playback can restart. Hold, release, radio off and shutdown release the route.
The stock script chooses the handset path using the traced EL71 and S75 volume selectors
([audio-scripts.md](hw/audio-scripts.md) facts 48, 49 and 60). No call profile has been
validated for headsets, loudspeaker or S68. Hardware speech remains unverified.

## D92. Separate PMB8875 and PMB8876 executables in the 132×176 package

2026-12-13, owner-requested port, starting with a diagnostic. D2 expands to the
132×176 SGOLD phones, beginning with the S66. The first D84 experiment shared a
bare flash executable with the S75 and S68. For installed firmware, D93 settled
on separate executables in a common package. The S66 uses `sgold-132x176` and
the S75 and S68 use `sgold2-132x176` (`tools/kit.py`). The original bootcore and EEPROM stay intact.

D38 still applies. Initial SGOLD RAM diagnostics must have no persistent writes,
including to stock FFS. The requested D66 exception is limited to staged SGOLD
RAM bring-up. D83 hot-code placement needs an 8 MiB fit check before use and D89
paging depends on verified card support. Neither is assumed for the diagnostic.
Physical testing and installation remain owner-supervised and gated on emulator
qualification. See [SGOLD startup](hw/sgold-startup.md).

## D93. Per-phone Flasher kits and built-in audio

2026-12-16 update. SGOLD2 builds retain audio verification and replace
portable ZIPs, split writes and generated undo buffers with a single
[compact firmware binary](flasher.md) for each supported donor.
The S66 kit stays separate. The original decision follows.

2026-12-13. Installed builds produce portable Siemens web-tools Flasher kits.
The full application targets are EL71, S75, S68 and S66. S75 and S68 share
one executable. The common 132×176 package also carries the S66 executable
because its PMB8875 startup, 8 MiB RAM target, DSP and NOR banks differ.
Use the board selected by the existing hardware probe to choose embedded
resources. Screen resolution alone cannot select a driver.

This extends D19, D75, D84 and D85. A configured build may include the
verified DSP stream, routing data, MIDI bank and temperature table in the
installed firmware. S66 uses its own stream and route. No extracted vendor
data belongs in Git. The owner permits these resources in the ZIPs. Never
include the complete backup, calibration, user files or rollback buffers.
Without a source for a given board, preserve the legacy resource path for
that board (except the DSP stream: since D12's 2026-12-14 amendment such a
board's image has no DSP). Preserve the bootcore, EEPROM and user volumes when installing.
Installed SGOLD2 mounts recognized stock volumes, continuing to recognize
existing FW89 disks. Only entirely blank data may be formatted automatically.
See [build instructions](development.md#flasher-kits).

## D94. EL71 Bluetooth and Android network sharing

Bluetooth starts off. The EL71 uses USART1 for the BRF6150 and leaves USART0
available for the console. Settings controls one worker that owns the controller.
The first network profile is PAN User over an authenticated, encrypted Classic
connection to a tethering phone. Keep the PIN transient. Test on a private
virtual network before physical trials. See [Bluetooth](bluetooth.md).

*Amended 2026-12-15:* Bluetooth works on the owner's EL71. The E71 has the same BRF6150 on the
same USART1 pins, PMIC OUTPORT reset and CLK32 slow clock, and its stock firmware starts it the
same way ([hw/board-e71.md](hw/board-e71.md#bluetooth)), so the E71 gets the same controls and
driver with no E71-specific step (its local name is `FW89 E71`). Each start writes one result
line (`bluetooth: controller ready …` or `bluetooth: start failed … step=…`) to the normal log,
so a release image's `dmesg.log` shows it; the `fw89 bt` commands stay debug-only.

## D95. Flash images answer the bootcore's service hook

The EL71's bootcore runs a flasher's keyless loader only when the firmware
slot's hook at 0xA008FE00 returns the phone's boot key
([uart-boot](hw/uart-boot.md) facts 20-27). Without it, an installed FW89 locks
out every keyless loader, including web-tools and flasher89. SGOLD2 flash images
therefore carry the header at image offset 0xFE00. The hook returns EEPROM block
52, or 320, in place from EELITE, and uses no RAM, hardware or start-up state.
The hook and its code sit in the first erase block. The kit installs the
startup block and body as one file, written upwards, and restores the startup
block last. A keyless loader then connects
after every step, so an interrupted write never needs the phone's key.
The bootcore still checks the key against its own HASH, so the hook can open
nothing that the phone's own key would not. Drivers carrying a phone's key are
private and are not distributed. The S75 and S68 bootcores remain unchecked.

*Amendment, 2026-12-17: every flash image.* The SGOLD and S75 bootcores read the header at
0xA0080100, the EL71, E71 and S68 ones at 0xA008FE00 ([uart-boot](hw/uart-boot.md) facts 29-31,
`tools/re/stock_bootsvc.py --check` over every stock). Every flash image now carries the header
at offset 0x100 and the SGOLD2 images also at 0xFE00; FW89's entry moves to 0xA0080110 behind it.
The hook looks for the key in each EELITE location of its image's phones. The owner's S66 had
locked out every keyless loader after its FW89 install.

## D96. Erase drives on every installed image

Settings → Storage → Erase drives, until now only on the installed S66, is on
every installed image: the EL71, E71, S75 and S68 too. It turns the whole data
region into one empty FW89 volume, whether the phone's stock FFS or an FW89
volume was there. The same screens and the same # confirmation as on the S66
(`ui/port/sgold_format.c`); the SGOLD2 side is `fw89_data.c`. Nothing is erased
unless every volume unmounts, or if a data block is chip-protected or shares a
read-while-write partition with code FW89 runs. After it, the flasher kit's
restore files no longer bring back the stock files: only the full backup does.

RAM boots and the S66 shell keep it out (build flag `FW89_ERASE_DRIVES`): a RAM
boot writes only the stock volumes, and the shell has no storage stack. SGOLD2
phones never ask at start, unlike the S66: they format an erased region
themselves, and an unknown layout still mounts nothing until Erase drives is
chosen. Tested by `test/emu/erase_drives_test.py`.

*Amended 2026-12-14 (the owner):* on the EL71 the erase takes 157 blocks of
about 1 s each, up to 4 s ([hw/nor-flash.md](hw/nor-flash.md) fact 4), and the
screen went dark under a static "please wait". The data layer now erases block by
block and reports `fw89_storage_progress()` (blocks done of the total, phase
erase/format/check; `platform/sgold_storage.h`, shared by `fw89_data.c` and the
S66's `fw89_sgold_storage.c` through `fw89_storage_progress.c`). The screen shows a
bar, "Erasing n of N blocks", the time left from the UI's measured average (after
three blocks), then "Formatting…" and "Checking…". The UI asks powerd for its
existing inhibit (an activity first, so the screen is at the normal level) for the
whole reset and releases it afterwards, back to what the rest of the UI asked for;
powerd is unchanged. Each reset ends with one console line,
`storage: erase timing blocks=… erased=… kib=… erase_ms=… avg_ms=… min_ms=… max_ms=…
format_ms=… check_ms=… delay_ms=… result=…`, the hardware measurement of fact 4.
The emulator erases instantly, so the debug console's `fw89 erase-delay MS`
slows each block for the test, which therefore runs on the debug image.


## D97. Charge-only mode's power state and the charging log

On the owner's EL71 (2026-12-14), switched off and charging (FW89's charge-only
mode), the level only fell, while with the phone switched on it charged. The
charger was detected (the charging screen showed). With a wall charger the stock
programs no charge current either (only its USB stack does, [hw/charging.md](hw/charging.md)
facts 15–17), so the difference is what FW89 draws in that mode.

Charge-only mode now sets the power state the stock has at start
(`power_charge_only()`): SUPPLY_ENABLE_1 = 0x0D ([hw/pmic.md](hw/pmic.md) fact 4;
until now only the audio set-up wrote it, so charge-only mode kept the PMIC's
reset value with VREG2B and VAUDREGB on) and the clock of the DSP that isn't
booted gated (`dsp_park()`, as the stock gates it between jobs,
[hw/dsp-boot.md](hw/dsp-boot.md) fact 13). Switching on boots the DSP and writes
0x1D as before.

Since the charger and the cable share the socket, powerd keeps a charging log on
the phone, in every build: a line a minute while a charger is in, in either mode
(`/data/powerd-charge.log`, at 64 KiB moved to `.old`). It is read with
`fw89 powerd charge-log` or from the data drive. Whether the change is enough is
only known from that log on the phone.
*Corrected 2026-12-14 (D98):* the stock does program a current with a wall charger, through its
charging state machine ([hw/charging.md](hw/charging.md) facts 15, 28–41). FW89 didn't then,
so the charging seen on the owner's EL71 was the hardware's own; since D98 the EL71 charges as
its stock does.

## D98. Charging follows each phone's stock exactly, with stricter faults

*Owner's decision, 2026-12-14. Replaces the proposed "supervised but stays off" of the same day.
Facts: [hw/charging.md](hw/charging.md) facts 28–51.*

**Policy, for every phone.** FW89 charges exactly as that phone's own stock firmware does: the
same requests and register writes, thresholds, timers and conditions. On top of that, FW89's
fault handling is stricter (below). Each supported phone's stock charging state machine is
investigated in Ghidra under
[T3.5c](tasks/T3.5c-charging-per-phone.md). **Charging stays refused on a phone until all its
inputs are decoded** (`power_charge_supported()`; the supply is then shown as paused,
"unsupported"). No current meter is available, so there is no bench measurement. Exact stock
parity takes its place, and the owner's first charges are attended (the checklist in
[powerd.md](powerd.md), "First charge on hardware").

**Where it stands:** the EL71 (EL71v45) is decoded and charges. Since 2026-12-15 the E71
(whose stock is the EL71's code and tables), the S75 and the S68 charge too
([hw/charging.md](hw/charging.md) facts 61-66): their tables and state machine are the EL71's,
the request-to-code mapping and the register bits are the EL71's; the S75 and S68 write
CHARGE_CONTROL once, as a value. Their PMIC event to charger-class path and stepped path are the
EL71's logic too (fact 68, read from the code on 2026-12-15; fact 67's "not decoded" is
closed), so FW89's EL71 implementation is the stock's there.

*Deviation, by the owner's decision (2026-12-15):* the S75 and S68 were enabled while fact 67's
two paths were still open, before the "refused until all its inputs are decoded" rule above was
met. The owner asked for charging on; it stays on. The paths were decoded afterwards (fact 68),
so what the rule still waits for is a stock trace of the one write on the bus and the attended
first charge (below). `charging.enabled` in `boards/<b>.toml` is where a phone is switched off
again should a path turn out to differ. No first charge on hardware has been made on the
E71, S75 or S68. RAM-boot images never charge (D38).

**What the EL71 does, the stock's** (`services/powerd/src/charge.c`, [powerd.md](powerd.md)
"Charging supervision"):
- a check every 5 s with the highest and lowest battery reading of the interval, both corrected
  for the board temperature; a battery window of board − 3 K between 0 and 45 °C, 5 K narrower
  after a failed check; a start only below 40 °C; "system OK" means the board at most 60 °C and
  the sampling health at least 80. In FW89 that health is a 0–100 count of good battery
  readings, standing in for the stock's AMC count (fact 42);
- full above 4150 mV, restart below 4000 mV, 2160 checks (3 h). The deadline is stretched while
  paused or busy;
- the three regulator paths:
  - **stepped**, when the board is outside 20–40 °C: 450 mA steps, code 4;
  - **pulsed**, at idle: code 5 for 97 ms, then off for (10000/duty − 100) ms in whole 4.615 ms ticks (none from duty 96: always on), the duty following the
    battery towards 4200 mV;
  - **on/off**, when busy: code 5 below 4100 mV, off above 4200 mV.

  Full comes when the duty is at most 20 (pulsed) or the current is 0;
- the stock's register writes (facts 15–17, 48):
  - codes 1–4 clear CHARGE_CONTROL bits 0, 1 and 4, then set bit 7 and the current;
  - code 5 clears bits 7 and 4 and then does an empty set;
  - a code is written only when it differs from the last one;
  - PM_CHARGE_UC goes high after the write and low for 0;
- a wall charger only (class 1, IRQ_STATUS_1 bit 0). USB needs the USB stack's negotiation, and
  the car-kit class needs accessory identification. FW89 has neither, so both are refused and
  logged ("unsupported").

**Busy.** The stock's "busy" input is layer-1 state 0x10, a dedicated channel (fact 49). FW89
uses a call that is being set up or connected (`TELEPHONY_EVT_CALL`, dialling to held). That
leaves out the stock's short dedicated channels: location updates, SMS and supplementary
services. FW89 then stays on the pulsed path, where the stock would switch to on/off for those
seconds. GPRS transfers are not layer-1 state 0x10 in the stock either.

**FW89's stricter fault handling:**
- **No stale data:** a failed or missing temperature or voltage reading pauses charging until a
  fresh one comes. The stock keeps its last value.
- **The overvoltage guard runs in every state:** above 4250 mV for more than 10 checks is a
  fault. The stock's guard runs only while the accessory supply is on (fact 51), so never with a
  charger in.
- **PMIC faults latch until the supply is taken out:**
  - battery overvoltage (IRQ_STATUS_2 bit 5);
  - supply short (bit 1);
  - unexpected charging (bit 2).

  The stock ignores bit 5 and uses the other two only for CHARGE_CONTROL bit 3 (fact 40).
- **A refused or failed write is a fault ("refused")**, and PM_CHARGE_UC goes low.
- Faults and pauses are published on `BUS_TOPIC_BATTERY`. The UI shows them as before, and the
  charging diagnostics view ([ui/README.md](ui/README.md), "Charging diagnostics") shows the
  state, the path, the code, the readings, the timer, the last fault and the last six changes.

**Not stock-exact yet, on the EL71:**
- the "busy" mapping above;
- the pulse edges follow powerd's loop, so a pulse is 97–110 ms rather than exactly 21 ticks;
- the stock's shadow keeps the code across an unplug except for bit 4, while FW89 forgets it
  and writes again;
- the stock reads the peak from the AMC's own peak channel, while FW89 takes the highest of
  its 2 s readings.

What the PMIC does with code 5 (bit 7 clear) is not documented, and FW89 does what the stock
does there.

## D99. The pulsed path's L: one reading at the end of each off period

*Superseded by [D107](#d107-charging-measurements-and-the-gauge-follow-the-stocks-amc-per-mode) (2026-12-17): D99 matches only the stock's charge-only sampling.*

*2026-12-14, after two hardware charges on the EL71 ended as full at about 4070 and 4030 mV.*

The stock's L is the lowest no-load battery sample of the AMC's cycle, from many samples a
second ([hw/charging.md](hw/charging.md) fact 54); FW89 reads the battery every 2 s. Two or three
such readings, taken in a pulse or up to 250 ms after one, read 4216–4250 mV on a battery
resting at 4010–4040 mV; e went positive and the duty fell to the full threshold (facts 52, 53).

**Decision:** while the pulsed path has a current, powerd takes one reading at the end of every
off period, just before switching the next pulse on, the most rested moment, and L is the lowest
of those since the last check (one a pulse: 10 at duty 20, 47 at 95). The 2 s readings give H
only then. On the stepped and on/off paths, and before the first pulse, the 2 s readings give
both, as before.

**Not like the stock:** the stock's minimum may come from any no-load sample, also mid-period;
FW89's comes from the ends of the off periods only, where the pulse's lift has decayed most.

**Duty 96–100** (amended after the third hardware charge of 2026-12-14, fact 55): the stock's off
period is whole ticks, (10000/duty − 100) ms × 1000 / 4615 truncated, so it is 4.6 ms at 91–95
and there is none from 96: the current stays on. FW89 had 3 ms off at 100 that its loop rarely
caught, so no reading came, every check paused for "no voltage" and the 2 s readings of the pause
resumed it, every 5–15 s. Now FW89 times the off period in the stock's ticks, keeps the current
on from duty 96, and then the 2 s readings give L as well, like the stock's AMC, whose samples
are all under current then. H takes every reading, in a pulse or not, as the stock's does
(fact 56).

**H above 4250 mV** (facts 58–60, after the owner's log of 2026-12-14 late): at duty 95 the
in-pulse readings reach 4.5–4.6 V with the rested L at 4.13–4.24 V. The stock has no limit on H
while charging besides the cap at 95, and FW89 does the same: it does not exceed the stock's
rules. The phone also switched itself off on charge, at duty 100 with low peaks too, so the
cause is open; each charging log now starts with the PMIC's turn-off reason. Whether FW89 should
add its own in-pulse limit (stricter than the stock, like D98's faults) is the owner's call. Each check logs the rest times
(`rest=`, `low-rest=`; [powerd.md](powerd.md), "Reports"), so the next hardware run shows how
far the lift decays.

## D100. NSH on the debug console

*Owner, 2026-12-15: the serial console should take normal shell commands (cat, ls, cp, rm, mkdir,
echo, ps, free, df, mount, hexdump), from NuttX's NSH rather than one-off `fw89` commands, with
the `fw89 …` commands unchanged.*

- **Where:** debug images (flash and RAM boot) link apps/nshlib (Apache-2.0, `nuttx-apps`) through
  `configs/common/shell.defconfig`. Release images keep no console (obexd serves only AT and OBEX
  there, as before) and no NSH.
- **Who reads the port:** still the 32 KiB command thread (D48) through `obexd_readline()`, so AT
  and OBEX keep sharing the port (D71). A line starting with `fw89`, or with the bare name of an
  FW89 firmware, UI or app command, goes to the same dispatch as before, byte for byte; `nsh LINE`
  and every other line go to one NSH session (`os/nuttx/adapters/shell.c`, `platform/shell.h`)
  that lives for the whole run and runs its commands on the command thread. NSH's own reader,
  banner and prompt aren't used, so the boot and readiness lines don't change. `nsh_system()`
  isn't used either: it ends the calling task with `exit()`.
- **No `fw89` builtin in NSH:** builtins run as tasks of their own, which would move FW89's
  commands off the command thread (stack check, terminal capture). FW89's names win when bare;
  NSH's `free`, `help` and `time` are reached as `nsh free` etc.
- **Commands:** NSH's defaults less what can't be stopped (no Ctrl-C reaches a running command:
  `top`, `watch`), what ends or reboots FW89 behind powerd's back (`exit`, `reboot`, `poweroff`,
  `shutdown`, `boot`), raw memory and code (`mb`, `mh`, `mw`, `exec`), RAM disks, loop devices and
  formatting, TFTP/wget/telnet, and users and passwords. 16 arguments a command.
- **Line editing** stays lib/obex's link's (the port is raw for OBEX): Backspace, and new: Ctrl-C
  drops the line (`^C`), the up arrow brings back the last line, the down arrow clears it, other
  escape sequences are skipped (they used to put `[A` into the line).
- **Cost** (EL71 debug, sgold2-240x320): about 38 KB of code and 2 KB of read-only data from
  nshlib and readline, 2.7 KB of netlib (ifconfig, arp); 32 bytes of static RAM; the session
  takes about 1.6 KB of heap at the first NSH line; commands use the command thread's stack (`ps`:
  3.5 KiB of its 32).

## D101. Logs on /data/logs: the system log, crash reports, the charging log

*Owner, 2026-12-15: a logs directory on the data drive; powerd's charging log moves there; the
serial console's system messages also go to `/data/logs/dmesg.log`, safely from any context;
crashes kept across the restart and written on the next start; both images.*

- **Where:** `/data/logs` (`PLATFORM_LOG_DIR`, `platform/logs.h`; `/data/fw89var/logs` since D113): `dmesg.log` and
  `dmesg.old.log`, `crash-<n>.log` (the last 4), `powerd-charge.log` and `powerd-charge.old.log`.
  The `.old.log` names keep D97's form so Files and a PC still see `.log` files. powerd moves the
  charging log of an older FW89 from `/data` at start, never over a file already there.
  `/data/logs` is made only when `statfs("/data")` reports sieffs: `mkdir` on an unmounted
  `/data` would make a pseudo-file-system node in the way of its next mount (Erase drives).
- **What counts as the system log:** what the serial console shows, less the debug console's
  command thread (replies to `fw89 …` and NSH commands, file dumps: `cat dmesg.log` must not feed
  itself; `platform_log_unlogged()`) and the OBEX/AT link (it writes `/dev/ttyS0`, not the
  console). So: every syslog/hal_log line (thread, interrupt, before the channel exists, the panic
  dump), the early UART lines (banner, `board:`, `imei:`, `boot:`, `PANIC stack overflow`), and
  services' stdout/stderr through the console gate (`powerd: …`, `fw89_main: …`, telephony's
  `DMM …`), also while OBEX mutes the console.
- **How, without blocking anyone:** the three console paths (`fw89_syslog.c`'s channel,
  `pmb887x_serial.c`'s `up_putc` and console gate, `pmb887x_lowputs`) copy into a 16 KiB RAM ring
  with interrupts off for the copy only: no sleeping lock, usable from interrupts, with locks held,
  before the OS runs and in a panic. Each line gets a 9-byte stamp (uptime ms, wall clock s); the
  writer turns it into `YYYY-MM-DD HH:MM:SS up=S.mmm ` as the charging log has. The ring and its
  text are pure C (`platform/logs/logring.c`, host test `test_logring`); the glue is
  `os/nuttx/boards/pmb887x/src/fw89_logs.c` (only os/ sees NuttX). A kernel thread `logs`,
  priority 60 (below every service), checks once a second and appends when 4 KiB wait or the
  oldest waiting line is 30 s old, and on `platform_log_flush()` (powerd's switch-off and restart
  before `sync()`, `fw89 logs flush`). It opens, appends and closes each time (no handle across an
  unmount). Lines from before `/data` mounts stay in the ring and are written with their own
  stamps; past 16 KiB unwritten the oldest are lost and the file says `[logs: N bytes lost]`.
- **Size and wear:** `dmesg.log` becomes `dmesg.old.log` at 128 KiB: at most 256 KiB, with the
  charging logs' 128 KiB and 4 crash reports of about 12 KiB, under 0.5 MB of `/data`. A boot
  writes about 14 KiB (S75 debug: 168 lines up to the idle screen). At idle (S75 debug in the emulator, from 20 to 36 s up: 4 lines, 311 bytes; the periodic one is telephony's summary every 30 s) about 0.2 KiB a minute, so at most two appends a minute, about 12 KiB an hour or 0.3 MB a day; a release image without the debug lines logs less. The emulator's clock reached only 36 s in 25 minutes idle, so a longer idle measurement needs the phone. sieffs appends a
  file's data and rewrites its header once at the close (D67), so a write costs the bytes plus one
  small record; the flash erases only when sieffs reclaims blocks, about one 256 KiB block per
  256 KiB logged. At the measured idle rate that is about one block erase a day, far from the NOR's 100,000 cycles a
  block spread over `/data`'s 157 blocks.
- **Crash reports:** a panic notifier copies the task, `file:line` and message, the registers, up
  to 128 stack words from sp and the ring's 2 KiB before the panic into `.sram_noinit` (internal
  SRAM), then, at NuttX's final panic step, up to 6 KiB of its dump; a magic and a CRC-32 cover the
  8.9 KiB record. The writer turns a valid record into `crash-<n>.log` (the last 4 kept) and logs
  `logs: crash report …` in `dmesg.log`. A flash image also writes it to the EXIT region at
  the panic (the crash writer, below).
- **A panic still stops the phone** (owner, 2026-12-15; D83 unchanged): no restart on any phone.
  A flash image writes the record to the EXIT region and prints
  `crash: report written to EXIT, seq <n>, <n> bytes in <us> us (…), stopped` (or `crash: exit
  record written to EXIT, seq <n>, no room for the report …` or `crash: report not written to
  EXIT: <why>`); the PMIC watchdog then switches the phone off (hw/watchdog.md, "FW89's policy"). A RAM
  boot has no crash writer and prints `crash: report kept in SRAM (no crash writer in a RAM boot),
  stopped`: its report is lost with the power.
  A restart (`hal_scu_reset()`, which keeps SRAM: the stock passes its restart record there,
  watchdog.md fact 31) was tried and worked in the emulator on the S75 and S68, but was refused:
  the EL71's restart must first switch off VBOOST, which also feeds the flash LED, over the PMIC's
  locked I2C (not possible from a panic), and the owner wants no restart on a crash on any phone.
- **The crash writer: the stock's EXIT log** (*owner, 2026-12-15: a crash stops the phone, the
  report survives the power-off; amended 2026-12-15: in the stock's EXIT region and format, not
  in a region of FW89's own*). The stock's crash and turn-off log (EXIT, A3FC0000 256 KiB in A
  halves on the EL71, E71 and S68, A3FE0000 128 KiB on the S75; [hw/exit-crashlog.md](hw/exit-crashlog.md))
  is read and written with **siesexit** (MIT, own repo, submodule `third_party/siesexit`; its
  doc/stock-exit.md has the format). Its board facts are the boards' `EXIT` region and
  `[exit] layout`, in `fw89_board()` at run time (one image serves two boards). The crashlog region
  at A0FC0000 (`kind = "crashlog"`) goes back to unused: nothing writes it any more, the map keeps
  it so the map hashes and region ids stay. Flash images with `/data` only (`platform/logs/exitlog.c`
  policy, `exitflash.c` flash glue, `hal/src/cfi/cfi_crash.c`); RAM boots, NSH and the S66 have
  none (`tools/ramboot/check_flash_writes.py` refuses `exitlog_*`, `exitflash_*`, `siesexit_*`,
  `hal_cfi_crash_*` and `cfi_exit_*` in a RAM-boot image).
  - *Records:* every FW89 write is one the stock accepts: nothing its walker treats as corrupt or
    as a reason to erase, and at least its boot free threshold (0xFDC bytes) left. A crash is an
    exit record (kind 3, type 7 with code 0x203/0x205/0x206 and the stock's FILE text for a CPU
    fault, type 2 for an assertion or `hal_panic`, ExitString `Address: 0x<pc>`), preceded by a
    firmware-info record when FW89's differs from the last one (FW89 version, git id with
    `-dirty`/`-debug`, build time, board, project `FW89`), and followed by the SRAM report as kind
    0x89 parts (≤ 255-byte records with sequence, index, count, length and CRC-32, siesexit's
    payload API). Short of room, only the exit record is written.
  - *At the panic* (`PANIC_KERNEL_FINAL`, after the dump): siesexit's append with callbacks only
    (no malloc, no locks, bounded stack), the program and erase steps in SRAM with IRQ and FIQ
    masked; EXIT is mapped uncached, so the MMU stays on. `hal_cfi_writable()` accepts EXIT only
    while the writer has it open, and the routines refuse any address outside it; EEFULL, which
    shares the S75's last bank, is never touched. A panic inside a NOR-driver command waits up to
    1 s for the chip's partitions (an interrupted `/data` operation), then writes. It never erases.
  - *At the next start* (the `logs` thread, once `/data/logs` exists): every unchecked FW89 exit
    record (status F8) becomes `crash-<n>.log` from its parts (or from SRAM, or a short file from
    the exit record alone) with the dmesg line `logs: crash report /data/logs/crash-<n>.log from
    EXIT seq <n>: <task> pc <pc> <where>`, and the record and its parts are marked checked (F0):
    they stay in EXIT, as the stock keeps its own. Then a turn-off record (type 1, `TurnOff!`, the
    PMIC's reason with the stock's texts), FW89's firmware info if it changed, and the stock's
    compaction when the free space is below the stock's threshold plus one crash. A summary line
    `logs: EXIT <n> crash(es) copied, turn-off seq …, firmware info …, … bytes free` follows. A region
    the stock would not accept is formatted (block header only). The start-time writer shares the
    NOR with sieffs: its short programs (SRAM routines, IRQs masked for one program) refuse while
    the driver is busy and retry. A compaction's erase (about 1 s on the phone) goes through the
    ordinary driver with IRQs on, like sieffs's own erases: EXIT is not in a code partition, but
    it shares a read-while-write partition with the end of `/data` (and EEFULL, read only at
    start), so the erase holds `/data`'s MTD lock (`fw89_data_hold()`) and sieffs neither reads
    nor writes that partition meanwhile (hw/nor-flash.md facts 7, 15). Only the panic-time writer
    keeps IRQs off, and it never erases.
  - *Stock compatibility:* the stock boots on an EXIT that FW89 wrote, lists FW89's records, and
    appends its own (EL71 in the emulator). The stock's compaction keeps only unchecked exit
    records, so checked FW89 reports (and the stock's own checked exits) go when it compacts.
  - *Tests:* siesexit `make test` (NOR simulator, a power cut at every program and erase, a model
    of the stock's checks after each step, the user's dumps); FW89 `test_exitlog`; emulator
    `test/emu/logs_test.py` on the EL71, S75 and S68.
- **An assertion in an ordinary thread** (`assert`, `DEBUGASSERT`, `hal_panic` there): NuttX
  doesn't panic but ends the thread's task, which for FW89's services is `fw89_main` with all its
  threads; the `logs` kernel thread lives on and writes the report (with the dump from the ring)
  within a second, before the watchdog switches the phone off. This is the one case where a
  report is saved today. A hang ended by the watchdog switches the phone off without a report.
- **RAM boot:** as on a flash image (the logs go to the phone's own `FFS_0`, as the charging log
  already did).
- **Release and debug alike:** no reason to differ (D66, D84): the release image prints less, so
  it logs less. `fw89 logs crash` is debug only.
- **Cost:** 16 KiB of SDRAM for the ring, 3 KiB of buffers, 8.9 KiB of SRAM (S75 debug: SRAM
  82,604 bytes of 96 KiB, boot stack included), an 8 KiB kernel stack.

*Amended 2026-12-15 (owner): the stock firmware makes a short sound when it crashes, and FW89 should
too, but one the owner can tell apart by ear.* **Crash sound:** at the end of the panic, after the
crash writer and before the phone stops (D83), `hal_pmic_crash_beep(true)` plays the sound on the
same PMIC key-click generator the stock's fatal exit uses
([hw/pmic.md](hw/pmic.md#crash-sound), facts 37–41). The stock plays `44 = 24, 46 = 5F, 42 = 08`,
one click at the longest duration with modulation 2. FW89 keeps the stock's level and gain
(`44 = 24`) and changes the tone to `46 = 2F` (modulation 1, duration 15). It plays **two clicks
150 ms apart** (`42 = 00, 08`, twice), about 0.3 s in all. The I2C writes are polled without the
bus or PMIC lock, the waits are busy waits that serve the PMIC watchdog, and nothing is
allocated. The code is in its own file (`hal/src/pmic/pmic_crash_beep.c`), with one call from the
panic notifier in `fw89_logs.c`. `fw89 crash-beep` plays it without a crash. **RAM boots don't
play it:** `46 = 2F` is not a write the stock makes, and D38 admits only stock values. Whether a
cleared and set KEY_CLICK_EN starts a second click, and what the codes sound like, is for the owner
to hear (`fw89 crash-beep` on a flash image). The emulator has no model of the generator
([emu-gaps/2026-12-15-pmic-key-click-crash-tone.md](emu-gaps/README.md#fixed-upstream)).

## D102. A second panel on the EL71/E71 image, chosen by the strap

*Owner, 2026-12-15: the prototype E71 has no picture; make its panel work. If a panel fails, keep
the backlight off as now.*

- **What:** the EL71/E71 image carries a driver for the stock table's type 3, the Epson
  PD161971A (`platform/display/pd161971a.c`, [hw/display.md](hw/display.md) facts 77–87), as
  well as the JBT6K71. `display_init()` takes it when the strap gives type 3 (any sub-variant,
  which the stock ignores for this type), on both boards: the stock's table gives type 3 for
  D0 and D1 following on every hardware ID.
- **Why at run time, not in the board file:** `boards/*.toml`'s `panel.driver` must equal the
  bsp board's LCD0 (the JBT6K71) and picks the board's DIF frame set-up; the PD161971A is a
  module variant of the same phone, told apart only by the strap, and one image serves both
  (D66). Its slower stock write timing is set by the driver through
  `hal_dif_set_write_timing()`; the DMA set-up stays the board's (the stock's is shared).
- **Unchanged:** a panel without a driver (type 1) still stops `display_init()` with −ENODEV,
  and the backlight stays off with it; the UI's error is logged as before.
- **Testing:** the emulator can't present the panel
  ([emu-gaps/2026-12-15-pd161971a-panel.md](emu-gaps/2026-12-15-pd161971a-panel.md)); the
  command stream is host-tested on a fake bus and the picture is for the owner to check.

## D103. The key click is the stock's PMIC key-click generator

*Agent, 2026-12-15: make the key press sound as the stock's, now that the emulator models the PMIC's generators.*

- **What:** with key clicks on (`FW89_SYS_KEY_CLICKS`), a key press plays the stock's click on the
  PMIC's key-click generator ([hw/pmic.md](hw/pmic.md) facts 39, 42): 0x44 = 0x62, 0x46 = 0x67 and
  0x42 with KEY_CLICK_EN over its routing. `hal_pmic_key_click()` makes the three writes; audiod
  calls it from its output thread for the key beep (`AUDIOD_BEEP_KEY`), which `sdk_audio_click()`
  and `fw89_audio_beep(FW89_BEEP_KEY)` still send. The SDK's API is unchanged.
- **Why:** the stock EL71 and S68 play this click on every key press; FW89's software beep was a
  stand-in that needed the DSP, audiod's pipeline and the media volume. The generator is the
  stock's path, and it works while a call or the synth has the DSP.
- **Phones:** every SGOLD2 phone (E71, EL71, S68, S75): their stocks have the same key-click
  player with the same values ([hw/pmic.md](hw/pmic.md) fact 44; 2026-12-18, the S75 was silent
  before: `audiod: key click -138` on every key). The SGOLD's (S66, S65) is its own output's
  (`out_sgold.c`). An output without a click (`-ENOTSUP`) makes audiod log it once and play the
  key beeps as the software beep.
- **Level:** the click has no level setting in the stock; the key tones level still silences it
  (nothing is sent at 0).
- **RAM boots:** the four values are on the PMIC allow-list for those phones (D38).
- **Testing:** host tests (`test/host/hal/test_pmic_crash_beep.c`,
  `test/host/audio/test_audiod.c`) and the emulator (`test/emu/key_click_test.py`: the three writes
  in the PMIC trace per key press, on the EL71 and S75). The sound on hardware is for the owner.

## D104. Bit 2's resource is CAPCOM1 CC5 on PM_RINGIN, started as the stock does

*Agent, 2026-12-15: the emulator models CAPCOM PWM; do what the stock's PASIC does for bit 2.*

- **What:** when the audio-routing script's first MONO_CONTROL or STEREO_CONTROL write with bit 2
  goes out, the route script's vote callback holds the stock's PWM pair ([hw/audio-scripts.md](hw/audio-scripts.md)
  facts 51, 62): CAPCOM1's timer runs at the stock's rest period (0x32 << 10 us = 51.2 ms) and
  compare channel 5, the PM_RINGIN pin in output function ALT2, has no compare, so the line stays
  low. When the last write clears bit 2, the timer stops and the pin is back as it was.
  `hal/ringin.h` (`hal_ringin_hold()`, `hal_ringin_release()`, `hal_ringin_note()`).
- **Why:** the stock holds the pair for exactly that time, and its tone player (SRT,
  [hw/srt.md](hw/srt.md)) changes the period per ringer note while it does. FW89's scripts only
  reach bit 2 in the call scenarios, so the line is silent today; the primitive is there for
  the SRT player.
- **Bit-exact since D105:** `hal_ringin_hold()` and `hal_ringin_note()` follow capcom_pwm_compute_period
  (A054D2AC), capcom_pwm_set_duty (A054D9A0) and capcom_pwm_start_timer (A054D5C0) register for
  register ([hw/srt.md](hw/srt.md) fact 22); the fixed prescaler 10 and compare mode 3 that this
  decision first allowed are gone.
- **Testing:** D105's emulator test plays SRT tones through it (the PMIC writes and the note
  lengths); the PWM on CAPCOM1 CC5 itself is not traced by the emulator.

## D105. The stock's SRT tones are played by a player written from the stock's

*Agent, 2026-12-15: the user chose the full stock-faithful player over a reduced scope.*

- **What:** `lib/srt` reads the stock's SRT tone streams and plays them as the stock's player
  does ([hw/srt.md](hw/srt.md)): the parser's commands followed in one call, one to three voices,
  the note lengths in the stock's ticks, the loops and the repeats, the three targets, the PMIC
  writes in the stock's order, and a crescendo when a table is given. The outputs are callbacks,
  so the player runs on the host. audiod plays one of the stock's own tones by number
  (`AUDIOD_REQ_SRT`, D105's row in [audiod.md](audiod.md)), alone, on the ringer through
  `hal/ringin.h`, with the PMIC's registers 0x40 and 0x42 through the route script's write. The
  image carries the stock's table of 42 tones in the stock region (the entry `srt-tones`, type 5),
  copied from the user's fullflash by shape and hash as the DSP stream and the audio script are.
  *Amended by D124: the table is bundled into the image itself and read from there.*
- **Why:** the stock's tones are the phone's own sounds, and its player's timing and register
  sequence are the reference for "matching the stock firmware". A tokenizer that only reported the
  commands could not play a tone.
- **Not stock-faithful yet, and said so in the code and the doc:** the crescendo table (RAM in
  the stock, not recovered: FW89 sets the gain at once), the DSP's command 7 (FW89 has no model
  of the synthesizer's tone format: a tone for the DSP alone is silent), the vibration motor (no
  driver), and the loader (the request names the tone by number). The ringer's pitch is as the
  stock's arithmetic gives it and is only verifiable on a phone.
- **Testing:** host tests of the parser and the player on synthetic streams and, with
  `FW89_FULLFLASH_EL71`, on the 42 stock tones; an emulator test of the PMIC writes and the note
  lengths (check.sh tier 4).


### Bluetooth PAN and remote shell

Normal boot tries the last PAN peer that supplied a link key and an IPv4 lease.
Explicit disconnect or radio off clears that preference. The pairing PIN is never saved.
The bond and SSH host key live under /data/settings and must be treated as private.

SSH is off at startup. With PAN connected, Settings → Bluetooth → SSH server
accepts 12–16 random digits and enables an interactive NSH shell with full device
access. The password starts with `Fw!` followed by those digits to meet the NuttX
character requirements on a numeric keypad. Connect with `ssh -p 2222 fw89@PHONE_IP`
using the IPv4 address in Bluetooth settings. Turning SSH off or dropping PAN stops
the server. Enable it again to set a new password. An Android tethering peer may
need a TCP relay from its Wi-Fi interface to PHONE_IP port 2222 for PC access.

### Empty music library on new installations (supersedes D37)

Flash and run no longer preload audio. Only emulator tests needing tracks generate
their own fixtures in their test directory. Existing user files are left untouched.

## D106. Helix for SGOLD2 MP3 and AAC-LC playback

Use the pinned Helix ARM kernels for ordinary MP3 and framed AAC-LC
playback in SGOLD2 debug and release images, including video. FW89 keeps
the framing, trimming and seeking logic. PacketVideo detects implicit SBR
at open and remains the fallback for HE-AAC, ADIF and other AAC variants.
MPEG-2.5 MP3 stays on PacketVideo because Helix requires a 12-bit sync word.
Keep the PacketVideo controls in `dsp-bench` so existing reports remain
comparable. DSP output, interpolation and explicit codec overrides are unchanged.

The [EL71 measurements](dsp-phone-bench.md#which-decoder-leaves-more-arm-time)
showed the clearest benefit for stereo AAC. MP3 results were mixed, especially
for video. Check longer music on hardware before drawing conclusions about
MP3 speed or fidelity. See [THIRD_PARTY.md](../THIRD_PARTY.md) for Helix terms.

## D107. Charging measurements and the gauge follow the stock's AMC, per mode

*2026-12-17, after the EL71 overvoltage event; accepted and implemented the same day (owner),
emulator-tested on the EL71, S75 and S68. Supersedes D99. Not yet bench-checked on hardware.*
*Amended 2026-12-18 by D121's amendment: the level shown rises while charging; the gauge is as
below.*

The stock's L and H are the lowest and highest battery samples of a 700 ms AMC cycle, and when
it samples depends on its mode: once per paging block when camped, every frame while layer 1
searches, back to back in charge-only mode ([hw/charging.md](hw/charging.md) facts 69–75). D99's
rested reading at the end of every off period matches only charge-only, and with a 10 ms off
time instead of one 4.6 ms tick. In normal mode it kept the duty at 95 on the EL71 while H reached
4576 mV ([hw/charging-overvoltage.md](hw/charging-overvoltage.md)). The stock's gauge never raises
the level from the voltage while charging ([hw/battery.md](hw/battery.md) facts 40–45); FW89's
followed the in-pulse voltage to 98 %.

**Decision:**
- the pulses switch in OS ticks of 4.615 ms from a hardware timer;
- L and H come from a 700 ms cycle (30 s while stopped or full), a cycle without a battery sample
  keeping the old values;
- while SieGSM isn't running (charge-only, or GSM off) sampling is dense, as the stock's mode 2;
  camped, one conversion per paging block over the stock's 89-entry schedule is a later step, and
  until then dense sampling, with transmit samples included, is a recorded difference;
- the gauge follows the stock's charging rules on the same L; doc/powerd.md gauge steps 7 and 8
  are replaced;
- **the PMIC's battery-overvoltage event (IRQ_STATUS_2 bit 5) is ignored, as the stock does**
  (owner, 2026-12-17): charging goes on, the event is only logged. The PMIC's own power-off
  (TURNOFF_REASON 0x01, logged in EXIT at the next start) remains the protection, as on the stock,
  which logged dozens of them on a real EL71 ([hw/pmic.md](hw/pmic.md) fact 43). The fault latch
  of `aadc2c16` then no longer applies to this event;
- likewise "short circuit during supply" (IRQ_STATUS_2 bit 1) and "unexpected charging" (bit 2)
  no longer stop charging (owner, 2026-12-17): as the stock, FW89 only clears CHARGE_CONTROL bit 3
  (which it never sets, so the stock's timed retry of setting it has nothing to do) and logs the
  event; none of the three reaches the state machine ([hw/charging.md](hw/charging.md) facts 7,
  40). The fault reasons `pmic-overvoltage`, `short` and `unexpected` go; the stock's own faults
  (the guard, the deadline) stay.

**As implemented** ([powerd.md](powerd.md), "Charging supervision" and "Battery gauge" steps
7–8): GPTU1 (free in FW89; GPTU0 T2A is NuttX's tick) runs the 60/13 ms tick, its clock measured
against the STM; the tick's interrupt converts the battery at the end of each battery slot of the
ring, before it switches PM_CHARGE_UC, so a sample in a 1-tick off period has 4.6 ms of rest.
The stock's mode-2 rate, traced on 2026-12-17 with pmb887x-emu f9718681db: one conversion every
5.188 ms, free of the pulses (fact 74). FW89 converts one slot a tick, at the tick's end, so at
duty 95 its L has the off tick's full 4.6 ms of rest where the stock's best off-period sample has
0–4.6 ms (median 3.8 ms, simulated over 700 ms cycles); both catch one in every cycle. The camped
paging-block sampling is not done yet: FW89 samples densely in
every mode. The fault reasons `pmic-overvoltage`, `short` and `unexpected` stay in the ABI and are
no longer set.

Charging tests on hardware stay paused until a bench check with a battery simulator.

## D108. MP3 synthesis as DSP jobs from the idle loop, automatic

*2026-12-17, requested by the owner; emulator-tested, not yet measured on hardware.*

The owner asked to switch MP3 playback to the approach of
[cx75_helix_decoder](https://github.com/siemens-mobile-hacks/patches-src/tree/main/cx75_helix_decoder),
which is proven on hardware: on the CX75 it cut the ARM load of 128 kbit/s MP3 from 25.8 % to
8.0 % and of 320 kbit/s from 28.2 % to 10.7 % (its README). It keeps only the bitstream and
Huffman decoding on the ARM (Helix) and runs everything after it on the DSP as long jobs from the
stream's idle loop, with interrupts enabled, instead of short commands inside the command
interrupt. FW89's previous mp3-dsp (DCT and window as 2,400 commands a second) cost more ARM time
than pvmp3 and was never automatic.

**Decision:**
- `mp3-dsp` is Helix (codec-helix dcc932e, `MP3SetDsp()`) with one DSP job per granule:
  dequantization (values up to 255) or Helix's coefficients, mid/side, alias reduction, IMDCT,
  overlap, frequency inversion, DCT and window; it is the automatic MP3 backend wherever the DSP
  takes FW89 code (EL71, E71, S75, S68), for files and video feeds. MPEG-2.5 stays on pvmp3 (D106).
- The worker is called from the 0801 stream's idle loop through a hook written over P:00C4–00C6,
  only over the stock words ([hw/dsp-boot.md](hw/dsp-boot.md) fact 26); memory in
  [hw/dsp-memory-map.md](hw/dsp-memory-map.md) fact 35.
- **Direct output** (added the same day at the owner's request): with the EQ flat, the PCM stays on
  the DSP as in cx75_helix_decoder. The worker appends each granule's kept frames to a FIFO in
  free XRAM and answers the stock block requests from it, through a shared request/answer pair and
  INT_TOMCU3. Seekable MP3s at 16, 22.05, 24, 32, 44.1 and 48 kHz play at their own rate. The
  stock's profiles convert 16–24 kHz on the DSP ([hw/dsp-audio-el71.md](hw/dsp-audio-el71.md)
  facts 52–53); cx75 reclocks the I2S itself. 8–12 kHz (MPEG-2.5, pvmp3) stay on the ARM path,
  not verified in the emulator.
- **Volume on the DSP:** the stock has no DSP gain for media (DSET_SCAL isn't in the media graph;
  volume is the PMIC's codes, facts 38–39 and 54), and cx75 leaves volume to the stock. So the
  worker applies audiod's digital gain (Q14, unity exact), ramped per block, next to the PMIC
  step.
- A non-flat EQ, a beep or a DSP error moves the playing track to the ARM path by a seek to the
  output's position. The EQ stays on the ARM: moving the biquads to the DSP isn't needed for the
  flat default. Measured in the EL71 emulator (GSM off, ARM time while playing), a 44.1 kHz
  stereo MP3 takes 7.2 % with direct output, 9.3 % with the DSP's PCM read back (before this),
  12.8 % with Helix alone, and 14.2 % with a non-flat EQ (readback and the EQ on the ARM); at
  22.05 kHz 4.6 %, 9.3 %, 24.1 % and 14.1 % ([mp3-dsp.md](mp3-dsp.md) "Measurements"). An EQ
  on the DSP would keep direct output with any EQ: 7 points of the ARM's time at 44.1 kHz, 9.5
  at 22.05 kHz, for biquads on the DSP's side (not done).
- While a packet channel holds the staging words (GPRS) or a traffic channel the XRAM, the
  playing track moves to the ARM path by the same seek, and the stream goes on with PCM blocks
  once the FIFO has played out. The C model on the ARM would be seamless but takes 14 ms per
  stereo granule in the EL71 emulator, more than real time at 44.1 kHz. Staying direct isn't
  possible: the packet mode writes into the job and the FIFO ([hw/dsp-memory-map.md](hw/dsp-memory-map.md)
  fact 38), so staging through MIDI's words or through free shared words corrupted the output
  during a PDCH, and the free XRAM can't hold those ranges elsewhere.
- **Owner, 2026-12-18:** the gap of about 31 ms when a packet channel starts during direct
  output is accepted for now, a known limitation ([mp3-dsp.md](mp3-dsp.md) "While the DSP is
  busy with GSM"). Two fixes are possible and not done: an early notice from layer 1, so that
  the ARM decoder starts before the switch, or running the queued jobs through the C model
  during the handover.
- **Owner, 2026-12-18:** video soundtracks keep MP3 synthesis on the DSP (the readback path),
  although it saves no ARM time today: video_bench's Xvid AVI with MP3 took 7,620 ms against
  7,420–7,610 ms on the ARM. AAC-LC in video follows the same rule (D122).
- A transfer refused with its ID still in word 0 (the flag cleared before the DSP dispatched it)
  waits for the DSP's real reply; one refused otherwise is sent again (a write only if not done,
  the job word only if the job isn't armed). A granule refused even then goes to the ARM alone:
  DSP MP3 stays on (once in about 30,000–48,000 commands in 3-minute plays).
- When a readback job can't run (traffic channel, packet channel, error), a bit-exact C model
  synthesizes the rest of that frame on the ARM. A frame that starts while the DSP can't take
  jobs (the driver is asked first), and the 16 after it, go through Helix's own synthesis; each switch restarts the synthesis state (a short
  transient). No low-reserve bypass. The C model alone is too slow for 44.1 kHz stereo (above):
  with it for every refused granule a 3-minute 44.1 kHz MP3 with a PDCH lost 529 ms to underruns
  in the audiod emulator test, with Helix 0–14 ms (three runs).
- Block requests follow the stock player: none is answered while flag 8 is still set, and one
  that came while a direct answer was pending is dropped when that answer sets the flag
  ([hw/dsp-audio-el71.md](hw/dsp-audio-el71.md) fact 55). Answering it overwrote the block the
  DSP hadn't taken: a 10 ms skip whenever a layer-1 cell search delayed an answer.
- cx75_helix_decoder has no licence, so nothing of it is copied: FW89's program, tables and
  driver are FW89's own, written from an understanding of the approach ([mp3-dsp.md](mp3-dsp.md)).

**Consequences:** commands 55 and 59 and the pvmp3 window hook are no longer used. AAC keeps
D106. Before release, measure ARM load and playback on hardware (`dsp-bench`, `fw89 decode
--time`, `cpu-info`), including calls, and revisit if the transfers eat the gain.

## D109. The S66 and S65 card: the stock's MMC sequence first, then SD; sector mode on both

*2026-12-17, owner, after the first S66 card build stopped at CMD8; implemented the same day,
host-tested; on hardware only through the owner's RAM-boot builds.*

The S66 and S65 stocks drive the RS-MMC slot behind the S1D13716 as MMC only
([hw/sgold-s66-card.md](hw/sgold-s66-card.md) facts 32, 35–37). FW89's SD-first probe sent CMD8,
which an MMC card ignores, and the first owner log showed this controller can report such a
command as answered.

**Decision:**
- an MMC-only board (`card_mmc_only`: the S66 and the S65, which share the S66's full image)
  identifies with the stock's sequence first: CMD0 twice, CMD1 with 00FF8000 at most 50 times,
  CMD2, CMD3, CMD9, CMD13, CMD7, CMD16;
- **the one timing deviation from the stock: 10 ms between CMD1 tries** (the stock retries at
  once), so a card gets at least 0.5 s to power up;
- only when CMD1 is never answered, SD identification follows (CMD0, CMD8, CMD55/ACMD41), with
  the response checks built for this controller. The stock has no SD path;
- sector mode is accepted on both paths: an MMC whose OCR reports sector mode gets the sector-mode
  bit in the following CMD1s, its capacity from EXT_CSD and block addressing; an SDHC card is
  found by CCS. The stock knows byte addressing only;
- /card stays read-only until the write path has run on a phone.

## D110. An SGOLD stock FFS FW89 may not use: RAM file systems, the UI starts

*2026-12-17, owner, for the two user-extended CX65 dumps ([hw/sgold-ffs.md](hw/sgold-ffs.md) facts
8–10); implemented the same day, emulator-tested (sgold-noffs).*

tools/sgold/full.py keeps refusing a stock whose volumes reach into FW89's image windows; only
the owner runs it. A phone flashed with such an image anyway must still boot.

**Decision:**
- the storage mounts a sector map only when the stock's own partition table lists exactly its
  blocks, none in FW89's windows; otherwise (or without any matching map) nothing of the flash is
  mounted or written, the NOR guard stays closed and the reason is logged;
- /data, /cache and /config are then tmpfs, like /tmp, and the UI starts normally
  (`FW89_STORAGE_RAM`): no setup screen, no format offer, nothing persists.
- *D124:* this layout check is the only gate on writing the S65/S66's flash; the S66's
  audio/calibration gate and the RAM boot's stream check before mounting are gone.

## D111. Installed packages run in place from the apps areas; .elf runs from RAM (amends D43)

*2026-12-17, owner, in conversation; builds on [research/rom-elf-apps.md](research/rom-elf-apps.md)
and [S9.2](spikes/S9.2-xip-apps.md). Replaces D43's "not in v1". Not yet implemented.*

**Areas**
- NewSGold (EL71, E71, S75, S68): the fw region shrinks to 0x80000–0x800000 (7.5 MiB, read-while-write
  partition 0 on every chip) from day one; the core image must fit it. Apps use 0x800000–0xF80000
  and the reserved 0x1000000–0x1800000. The stock region and the crash log stay where they are
  (stock compatibility of the exit area).
- Until FFmpeg is a package, the EL71/E71 image (8.0 MiB) is allowed past 7.5 MiB: the build
  prints how far over it is, and on those two phones the apps area starts above the image's end
  (about 0x880000). The S75/S68 image (7.2 MiB) is held to 7.5 MiB at once. The commit that moves
  FFmpeg out turns the EL71/E71 warning into an error and starts their apps area at 0x800000.
- SGOLD: the stock firmware space FW89 does not use, per layout, read from each stock's partition
  table, outside every volume, BCORE, EELITE and EEFULL and outside the flash partitions holding
  FW89's code (layout A: 0x1000000–0x1800000; layouts B: 0xA0000–0x840000 and the span after
  FW89's body). First, every SGOLD image carries the DSP startup stream itself: FW89 reads no stock
  bytes at run time.
- A phone whose flash FW89 can't write (CF75, SK65's second die) still runs packages from an apps
  image written by the flasher; its core and apps images are always flashed together.

**Linking**
- Imports are by name with their provider (the core or a library package) and an optional
  minimum provider version, recorded by the SDK at build time. Shared structures carry versions,
  checked at link time.
- Installed packages get direct calls written in at install (no run-time table). After a core or
  library update every dependent is relinked automatically (a fresh copy in the append-only
  store; first boot after a core update). A package whose import is gone becomes "needs
  rebuild"; the rest keep working.
- An .elf run from /data or the card is loaded into RAM and linked at load, with one veneer per
  import (RAM is out of BL range of the core).
- Small helpers may be linked into a package where that is faster; large libraries are shared.

**Packages**
- Input: a relocatable .elf (`ld -r`, SDK) with a `.fw89.manifest` section (name, version, kind:
  UI app, console program or library; entry points; icon; stack size; SDK and structure
  versions), `.fw89.exports` for libraries and `.fw89.hot` for hot code; or a `.pkg89` zip of
  several such .elf files and resources, installed together. Zip inflate stays in the core.
- Installed: header with state and commit words, relocated code and read-only data, the `.data`
  image and `.bss` size, hot code, exports, a compact patch list with original addends (for
  relinks and for re-emitting the .elf), import names, uncompressed resources mappable in place,
  a checksum. No signing, no prompts.
- Install order is free: a package missing a provider waits ("waiting for X") and links when it
  arrives. Circular dependencies are refused. The latest install of a name wins. Uninstalling an
  app removes its bundle's libraries nothing else uses; a library in use is not uninstalled.
  Every package, built-in ones included, can be uninstalled from Files, the terminal and
  Settings → Apps. Compaction is automatic. An update that doesn't fit says so; no space is
  reserved for FW89's own packages.
- Hot code goes to SDRAM on first use and leaves when memory runs short; chosen by the
  benchmarks, with hand marks overriding. Package variables are allocated only while in use.

**Running**
- Opening an .elf in Files runs it from RAM; Install is a menu item. Console programs run as their
  own task (16 KiB stack by default, manifest overrides), Ctrl-C kills them. Out of memory fails.
- Protection: all code read-only once placed (flash, SDRAM hot code, vectors, page tables), the
  zero page unmapped, guard pages under program stacks; a fault in a console program kills that
  program only.

**What the user sees**
- `/app` read-only: `/app/bin` (programs, flat, names from the manifest; a clash loses to a
  built-in command), `/app/lib` (libraries), `/app/share/<package>/` (resources), shown in Files
  and, over the data cable, as the OBEX root folder Apps (doc/obex.md). `/app/bin` is on the
  terminal's PATH, by bare name.
- **Reading /app gives the package back** (owner, 2026-12-18; before, a file read as its raw
  record, which installed nowhere). A module is `/app/bin/<name>.elf` (`/app/lib/` for a
  library); a bundle's head (the module named like the bundle, else its first) is
  `<name>.pkg89` with the bundle's modules, its `share/` files and LICENSES.txt. The file is made
  from the records as it is read (`lib/appstore/src/emit.c`): its size is known at once (stat,
  seek), any range is made on its own, the store is held for one piece of at most 16 KiB at a
  time, and nothing is built in RAM (the .pkg89's CRCs are summed first, a part at a time,
  with the store let go in between). Records the store moves or relinks meanwhile give the same
  bytes; an update gives -EIO. Installing it on any phone of the family, or after a firmware
  update, links as the original. (D133 amends what follows: one symbol per region, no
  relocation for a branch inside a region, a region offset in an own pointer.) It is a
  relocatable ELF with the original's regions, every
  relocated word back to the addend the compiler wrote (a BLX stays a BLX: the record keeps
  which branches were), its relocations, imports, exports, entry and manifest. The flasher's
  records are written by the same code and read back alike. What is not the original's: one
  section per region (the compiler's sections merged as the phone lays them out), one local
  symbol per relocation instead of the compiler's symbols, the relocations sorted by place, no
  debug or attribute sections, the .pkg89's members stored (not deflated, so larger: ffmpeg
  2.1 MB against 0.94 MB) with the head's version as the package's. Reading it again after
  installing it gives the same bytes (test_appstore.py `test_reemit`, which also compares
  every default package with the build output). To make this possible, records keep their
  relocations sorted (`reserved[1]`); an older record shows as stale and is relinked, which
  sorts it. Not chosen: copying the original file into the apps area (twice the flash); a
  format of FW89's own (it would not be the file the SDK and the kit install).
- An Apps menu item, under 1 for now, lists installed UI apps. Settings → Apps shows everything
  known per package (name, version, sizes, hot code and RAM in use, state, dependencies) with
  Uninstall.
- The kit makes two files per phone: the core .bin and the apps-area .bin; flashing the apps .bin
  replaces the area. RAM-boot images carry no packages; the complete .img from the card keeps
  everything.

**Order and performance**
- FFmpeg first, then Java with MIDP, the larger audio codecs, the readers, the rest; a benchmark
  for each, comparing built-in, all-flash and SDRAM hot code, in the emulator and on the owner's
  EL71 and S66. A package more than 3 % slower than built in stays built in on that phone family
  (the owner may revisit this).
- The SDK gets a guide and templates (a UI app, a console program, a library, a .pkg89).

*Implementation (branch fw89-packages), step 1, the SGOLD stream:* the S66 DSP startup stream
and the route tables are in every SGOLD full image and RAM payload (`tools/sgold/audio.py`, from
`FW89_AUDIO_S66` or `FW89_FULLFLASH_S66`); without a donor the build warns and the DSP stays off,
as on the SGOLD2. The stock's copies are never read. The S66 storage no longer depends on them:
only the EELITE battery calibration is still snapshotted before storage may make its bank busy.
The S66 Flasher kit refuses an image without the stream. The stock partition table is still read
at start to cross-check the volume maps; step 4 moves that check into the apps store's header.

*Step 2, the SDK side (SDK 0.44):* a module is ARM code linked with `ld -r` by
`tools/sdk/fw89pkg.py` (`sdk/elf/module.ld`: one section of each kind, unwind tables dropped,
only the entry point and the exports global). Its manifest is NUL-separated `key=value` records
from `fw89/package.h` (`FW89_CONSOLE`, `FW89_UI_APP`, `FW89_LIBRARY`, `FW89_STACK`,
`FW89_REQUIRES`), or from options for sources without one; `abi=` lists every versioned
structure (`FW89_STRUCT_V_<NAME>` before each public structure, `fw89/abi.h` generated). The
tool writes `.fw89.imports` (name and provider per import) and refuses names nobody exports,
Thumb code unless asked (`--thumb`), TLS, constructors and relocations the phone can't apply.
The firmware exports every SDK function and the names of `sdk/exports-libc.txt`, each with a
mask of the structures it passes (generated, followed through typedefs and members); a module is
refused when one of them is outside the firmware's `[FW89_STRUCT_MIN, FW89_STRUCT_V]`. The phone's
linker is `lib/elfload` (POSIX, host-tested by running modules under qemu-arm and by damaged
files under ASan). Hot code is chosen from PC samples (`fw89pkg.py hot`, e.g. from
`java_bench.py --samples-out`) up to a budget, with `FW89_HOT`/`FW89_COLD` marks winning. A build
leaves `build/<image>/sdk` (headers, `exports.txt`, `sdk.json`) and builds the four templates of
`sdk/templates` with it. Not chosen: per-import struct versions in the import records (the
manifest's one list is enough); a `.pkg89` with its own format (a zip keeps the inflate in the
core, D111).

*Step 3, running from RAM:* `sdk/src/program.c` reads a module whole, links it with
`lib/elfload` against the export table into one page-aligned block for code, veneers and hot
code, made read-only once linked (`platform/memprot.h`), and a data block. Every image's text,
`.sdram_text`, vector page and page tables are read-only after `memprot_lock_image()`; the RAM
boot's pager keeps its own L2 tables writable (it fills them on faults). A console program is a
task of its own (`platform/program.h`) with a guard page under its stack (16 KiB unless
`FW89_STACK`), stdin and stdout on pipes to the terminal, and malloc, calloc, realloc, free,
strdup and strndup tracked per program and freed when it ends. A data abort, prefetch abort or
undefined instruction of a program's task (in its own context, IRQs on, the scheduler unlocked)
resumes the task at the top of its stack in an exit path that writes the reason to the terminal
and exits with 128+signal; any other fault goes to NuttX as before. Ctrl-C sends SIGINT (a
program's blocking call returns EINTR) and sends the task to the same exit path when it is next
seen in its own code, or after 2 s wherever it is: that late case can leave a core lock held,
which is the risk taken instead of a stop that never comes. A UI app from a file takes a free app
slot, runs like a built-in one and is unloaded at the next UI tick after it closes, with its
timers and subscriptions. Programs run at SCHED_FIFO 40, below the services, the UI and the Java
VM (NuttX has no time slicing: a program that never waits must not starve powerd's watchdog
lease). The stack check at context switches (NuttX patch 0008) stops a program instead of the
phone. Osmocom's `--wrap=exit` covers the whole firmware, so its hook now acts only in the
telephony task's own group. The S66 emulator has no card and its images no debug console, so
its program tests come with the apps area (step 4). Not chosen: running modules in place from
the file system (no XIP fs here); a process with its own address space (the MMU has one map,
D16); killing a program by deleting its task (its heap blocks, pipes and locks would stay).

*Step 4, the store, the installer and their UI:* see D114 (the areas and the image files),
D115 (the store) and D116 (the installer and the UI). The S66 program tests of step 3 are still
open: the S66 emulator image has no debug console, and the S66 apps area is checked by the
host tests and `stock_volumes.py --check` only.

*Amendment, FFmpeg as a library package (owner 2026-12-18: "Move FFmpeg first", then Java+MIDP,
the larger codecs, the readers; each move with an on-phone benchmark, the 3 % rule per phone
family, SGOLD and NewSGold reported apart).* The video engine calls the 40 FFmpeg functions it
uses through one table (`services/video/src/ff.h`, `ff.c`): FFmpeg built in, or the "ffmpeg"
library package's exports, which the store looks up by name for the core
(`video_set_library_ops`, `sdk/src/store.c`). The package is opened like a program's library
(its variables and hot code mapped, counted) for as long as a video is open, so the store
refuses writes meanwhile; `video_ffmpeg_use()` picks one for the benchmark. Without FFmpeg built
in (`FW89_VIDEO_FFMPEG_PACKAGE`, the installed S66 image: it didn't fit its flash with it, and
leaves 1.47 MiB free without) a video opens only with the package installed, else -ENOPKG
("Install FFmpeg (ffmpeg.elf) to play videos"). The SDK exports 19 more libc and libm names that
FFmpeg imports (`__assert` for debug builds). `tools/sdk/ffmpeg_package.py BUILD OUT` builds
`ffmpeg.elf` (code in apps flash) and `ffmpeg-hot.elf` (the objects D83 runs from SDRAM in hot
code instead, 554 KiB) from a build's FFmpeg objects. `fw89 ffbench FILE [RUNS]` decodes the
file every frame without sound with each variant installed, in alternating order, and compares
the CPU's busy time (medians) with the built-in one, on the console and in
`/card/fw89var/logs/ffbench.txt`. The NewSGold images keep FFmpeg built in until the phone
benchmark decides; the emulator can't (its memory timing charges uncached and cached code
alike, emu-gaps 2026-12-06). Not chosen: linking the engine itself against the package as a
module (the engine is core code and runs without the store); a second copy of the engine in
the package (two engines to keep in step); weak symbols (the image would still need FFmpeg's
code to link).

*Amendment, installs never starve the phone (owner 2026-12-18, after `install ffmpeg.elf` on an
EL71 ended in "wdt: powerd missed its heartbeat for 10098 ms, switching off" with the UI
frozen).* The install ran in the UI thread, at the default priority 100 that powerd shares, and
FW89 schedules FIFO without time slices: a program's wait for the chip polls (a full write buffer
is about 2 ms on the M58PR512LE, and FFmpeg is 1.6 MiB of them), so powerd didn't run until the
whole install was done. The emulator, whose flash then finished at once, didn't show it; a debug
command that gave it the chip's times reproduced the lapse (10069 ms). Since pmb887x-emu takes
the chip's program and erase times itself, the command is gone (owner, 2026-12-19) and the
emulator's tests of installs run on those times. Now
an install or uninstall from the UI is a job (`fw89_store_job_start`, `fw89_store_run` in
`sdk/src/store.c`): its own thread at priority 80, below the UI and the services, as Files' copies,
while the store's other calls answer at once as if nothing were installed (count 0, -ENOENT,
-EBUSY for a program, a library or /app) instead of waiting for the flash. The store counts its
flash work (`appstore_env.progress`: bytes programmed, an erase counting its block, against what
each allocation expects), and Files, Settings → Apps and the terminal show it: a progress dialog
with the package's name, and "installing ffmpeg: 40%" lines. Each erase or program still holds
the flash's own lock (/data's, or the SGOLD bus lock) for that one operation only, and the
pieces the store writes never share a partition with anything FW89 runs (`classify`), so no
suspend is needed. A switch-off in the middle leaves an uncommitted record that the next mount
skips and the next install erases (the power-cut tests, host and emulator). Not chosen: polling
with a sleep in the CFI driver's program wait (every program of /data, the crash writer and the
bare build would change, and a 2 ms buffer would wait a whole tick); raising powerd's priority
(any other service at 100 would starve the same way); the job at priority 1 (the Java VM's
background loop and the DSP benchmark run there and would keep it from ever finishing).

*Result, FFmpeg's benchmark on the owner's EL71 (2026-12-18, 771e3bb7 debug, 5 runs each, CPU busy
time medians, `ffbench.txt`).* H.264 (500 frames, 320 x 240): built in 73.7 s, the package from
apps flash 74.8 s (+1.6 %), with hot code in SDRAM 73.3 s (−0.5 %). MPEG-4 Part 2: 27.3 s,
26.4 s (−3.3 %), 28.2 s (+3.3 %). Each variant's runs spread by 3–7 s, more than any difference
between them: code run in place from apps flash costs nothing measurable, and the hot variant
gains nothing, so it isn't kept. No heartbeat lapsed during the installs.

*Amendment, the install's progress by time (owner 2026-12-18: the bar sat at 0 % for about a
minute, jumped to 7 %, then hung at 99 % for about 10 s).* The bar counted only flash work
(bytes programmed, an erase as its block), while an install also reads the file, links it twice
and scans the area, all CPU, and an erase takes far longer per byte than programming. Now the
store reports its steps (`appstore_env.step`: check, room, link, write, finish) and its flash work
apart (`struct appstore_work`: erases and bytes, done and expected), and the bar shows time: the
time spent over that plus the rest's estimate. The estimates come from the file's and the area's
size, the chip's typical erase and buffer times from its CFI table (`apps_area_times`), and per-MiB
CPU costs set from the emulator's measured steps times six (its CPU runs about six times the
phone's: ffbench's H.264 frames, 25 ms against the phone's 147 ms); a step that counts its work
(bytes read, erases, bytes programmed) is extrapolated from its own rate, and the CPU's later steps
are scaled by how long the check took. The step shows under the bar ("Checking file", "Making
room", "Writing", "Finishing") and in the terminal's lines, and each step's time goes to the
console (`store: step write 9120 ms, 0 erases, 2028 KiB programmed`). Measured with the EL71's
flash times in the emulator, a 2 MiB ffmpeg.elf: read 20 ms (from /data), check 850 ms, room
110 ms (2690 ms with erases), link 1700 ms, write 9.3 s, finish 200 ms. Two cheap fixes: the area
scan (every page read for "erased", live pages found by a linear search per page) took 2040 ms
and now takes 110 ms, and the CRC over the record (twice per install, and once per record at every
start) is by table instead of bit by bit. Not chosen: a bar per step (it restarts four times);
linking once (the record's size depends on the relocations the first link counts).

## D112. The GSM/GPRS stack survives the heap running out: a reserve allocator, not per-site patches

*2026-12-17, owner; implemented the same day (branch fw89-gsm-oom), emulator-tested
(telephony-oom). Details in [gsm.md](gsm.md) "When memory runs out".*

Osmocom asserts on, or doesn't check, about 500 allocation sites; patching each one is not
maintainable.

**Decision:**
- every talloc/msgb allocation of the stack goes through `port/osmo_mem.c`: the heap first, then,
  for requests up to 5 KiB, a 48 KiB reserve taken when telephony starts (14.7 KiB peak measured);
- larger requests fail at once and their callers are patched to fail cleanly (RLC/MAC control
  block and TBFs, LLC primitives and frames, SNDCP, the modem's TUN path);
- while memory is short the stack sheds load (TUN input, the TUN queue, layer 1 data
  indications) and logs each episode once.

## D113. Every file FW89 writes for itself lives under /data/fw89var

*2026-12-18, owner, after the S66 showed no dmesg.log or powerd log; implemented the same day
(branch fw89-var), emulator-tested (logs, sgold-full and the suites that write these files).*

**Decision:**
- FW89's own files on the phone's disks go under `/data/fw89var/` only: logs (`logs/`: dmesg,
  powerd), settings, Java's record stores, options and switches, the media index and other caches,
  Bluetooth bonds, telephony and SMS state, browser data, test and debug switches, and marker
  files such as the offline-charge flag. Nothing of FW89's is written elsewhere on /data, and
  nothing at all on /cache or /config (the stock's volumes).
- The user's own folders stay where the user sees them (Java/<Game name>, music, pictures,
  sounds, documents); FW89 creates only the folders it needs for them, as D68 and the J2ME folder
  decision say.
- No migration of files at the old places: the firmware is not public yet.
- Every board gets the same layout, the SGOLD phones included; the log writer runs there too.
- Files shows `/data/fw89var` like any other folder, browsable and writable (*owner,
  2026-12-18*). Its old rule hiding `apps`, `cache`, `settings`, `telephony` and `sms` at /data's
  top is gone: everything it hid is now inside `/data/fw89var`.

**Implementation:**
- The root is `FW89_VAR` in `platform/include/platform/paths.h` (with `FW89_VAR_LOGS`,
  `_SETTINGS`, `_APPS`, `_JAVA`, `_CACHE`, `_TELEPHONY`, `_SMS`, `_TEST`) and, for apps,
  `FW89_DIR_VAR` in the SDK's `fw89/fs.h` (`FW89_DIR_APPS` under it); test_sdk checks the two
  agree. Java's `fw89.midp.Centre.OPTIONS_DIR` and the SSH paths in `pan.defconfig` (Kconfig
  strings) spell it out; lint rule `fw89var-path` keeps every other copy out of the code and
  checks those match. lib/settings has no default directory any more (lib/ can't see platform/):
  callers pass `FW89_VAR_SETTINGS`.
- Directories are made with their parents (`safefile_mkdirs()`, never `/data` itself: D101's
  pseudo-file-system node); the debug commands `fw89 fs write/touch/fill` make theirs too.

| Before | Now |
|---|---|
| `/data/logs/` (dmesg, crash reports, powerd's charging log) | `/data/fw89var/logs/` |
| `/data/settings/` (namespaces, `app-<name>`, `wallpaper`, `pan`, `ssh.host`, `ssh.passwd`) | `/data/fw89var/settings/` |
| `/data/apps/` (`<app>.<name>`, `files.pause`) | `/data/fw89var/apps/` |
| `/data/java/rms/`, `/data/java/options/`, `/data/java/{nojit,jazelle,nojazelle,trace,fatal,hang}` | `/data/fw89var/java/…` (the jars stay in `/data/java`) |
| `/data/cache/mediad/` (index, thumbnails, play queue) | `/data/fw89var/cache/mediad/` |
| `/data/telephony/both.cfg` | `/data/fw89var/telephony/both.cfg` |
| `/data/sms/` (FW89's slot files; `/data/System/SMS/SMS.dat` is the stock's and stays) | `/data/fw89var/sms/` |
| `/data/fw89-test.cfg`, `/data/powerd-test.cfg`, `/data/.offline-charge` | `/data/fw89var/…` (`/card/fw89-test.cfg` stays) |
| `/data/rate`, `/data/stress`, `/data/rww.bin` (`fw89 fs` tests) | `/data/fw89var/test/…` |

- Not moved, the user's: `/data/java` (jars), `/data/music` (playlists), `/data/Sounds`,
  `/data/System`, the stock's folders. powerd no longer moves charging logs of an older FW89.
- **Why the S66 had no logs:** the log writer (`fw89_logs.c`, with `logring.c`) was built and
  started only for NewSGold images (the board Makefile's `CONFIG_FS_SIEFFS` branch), and the
  console, syslog and early-boot output fed its ring only outside `CONFIG_PMB887X_SGOLD_DIAG`
  (`fw89_syslog.c`, `pmb887x_serial.c`, `pmb887x_start.c`). SGOLD full images got the weak stubs, so
  nothing reached a file. Now every SGOLD full image feeds the ring and builds and starts the
  writer, before the stock volumes mount (it waits for /data's sieffs), sgold_powerd flushes it
  before `sync()` at switch-off, and the EXIT crash writer stays NewSGold-only (`crash: report kept
  in SRAM (no crash writer on SGOLD)`). The S65/S66 charging log (D120) is in the same folder.

**Amendment** (*owner, 2026-12-18*, after an S75 whose /data didn't mount kept no log at all):
- While `/data` is not a mounted sieffs but the card is, the system log goes to
  `/card/fw89var/logs/dmesg.log` (`FW89_CARD_LOGS` in `paths.h`), with the same rotation; it goes
  back to `/data/fw89var/logs` as soon as `/data` mounts. Each switch is a line in the log
  (`logs: /data is not mounted: …`, `logs: /data mounted: …`). Nothing else of FW89's goes to the
  card, and the card's folder is the only FW89 folder outside `/data/fw89var`.
- `fw89 dmesg` prints the RAM ring (the last 16 KiB of the log), and Developer's System log page
  shows its newest lines (`fw89_system_log`, SDK 0.45): both work with no disk at all.
- SGOLD and SGOLD2 alike (D117): the same writer and ring; `flashmap_freeze()` before the switch-off
  is on the S65/S66 too (`sgold_power.c`, through `fw89_sgold_storage.c`'s bus lock). The SGOLD
  phones have no restart path, so only the switch-off waits.

## D114. The apps areas: flash map 3, pieces, and the kit's second file

*2026-12-18, fw89-packages (D111 step 4), not yet on hardware.*

- NewSGold flash map version 3 (`boards/*.toml`): `fw` is 0x80000–0x800000, a new apps region
  `apps_low` follows (0x800000–0xF80000), the stock region and crash log stay, and `apps`
  (0x1000000–0x1800000) is the second span. `[flash] image_into_apps` (EL71, E71) lets the image
  run past 7.5 MiB with a build warning; the first span then starts at the erase block after
  `_fw89_image_end`. A release S75/S68 image over 7.5 MiB fails the build; debug images
  (emulator only: main's S75 debug image is already 7.7 MiB) may run into the apps area on every
  NewSGold board (`boardgen.py --image-into-apps`, passed by `fw89.py` for `--debug`). Image headers list only the
  regions an image places (fw, apps, stock, crashlog): the S75's 11 regions no longer fit 10
  header entries; only tools read that table.
- SGOLD: each layout's span is D111's window minus every block the stock partition table lists
  (EXIT included), the sectors holding the table, and reserved sectors (`tools/re/stock_volumes.py
  layout()`, `--check` over every local SGOLD dump). Layout B's table lies at 0x21CBF4, so
  0x200000–0x220000 stays out. The S66 audio sectors (0x1180000–0x11C0000) stay out as the
  pooled disk keeps them out; a pooled S66 has no apps area (the pool owns those sectors). The
  SGOLD crash log's sector (D117: layout A 0x17E0000–0x1800000, layouts B 0x7E0000–0x800000) is
  outside the apps area, so that writer and the store never share a block; on layouts B
  0x800000–0x840000 goes too (it shares FW89's body's partition, so it would be flasher only, and
  it keeps the layout at three runs). The
  apps area is mapped uncached on the SGOLD (its static MMU map); code runs from it uncached.
- Pieces: the firmware cuts the spans at the chip's read-while-write partitions
  (`fw89_apps_flash.c`, `apps: piece` console lines). A piece whose partition is all apps area is
  writable at run time. One whose partition also holds what FW89 only reads (the stock region,
  the crash log, the image's tail) is "flasher only": programming there would turn those reads
  into status reads, so only the flasher fills it and the store runs records there in place but
  never writes them. A partition another writer shares (/data, a stock volume) is left out. On
  the EL71/E71/S68 all of `apps_low` is flasher only (partition 1 also holds the stock region);
  on the S75 its partitions 4–6 are writable and the part in partition 7 is flasher only (with
  a debug image, whose tail reaches A083FFFF, partition 4 is flasher only too).
  On the S66 (layout A, 2 MiB partitions) A1000000–A117FFFF and A11C0000–A11FFFFF are flasher
  only (partition 8 also holds the audio sectors) and A1200000–A17FFFFF is writable (S66
  emulator boot log).
- The kit writes the core image as before (never reaching the apps area) and the apps area as
  one erased file per contiguous run, `..._Apps<n>_From_<addr>.bin`, as `fw89.py flash
  --apps-out` makes them: no file covers the stock region, the crash log or any other region,
  so the crash log is kept for the stock firmware (owner, 2026-12-18; at first one file ran
  from the first span to the end of the last and erased the crash log). `fw89.py flash --package FILE` installs packages into both (the kit's tool,
  `tools/appstore/`, is lib/appstore built for the host, linked against the image's own export
  table read from its ELF, flasher-only pieces first). The S66 flasher gets no apps file yet:
  erasing 0x1000000–0x1800000 conflicts with `full.py`'s checks and the undo flow.
- Not chosen: one flat apps region with the stock region moved (stock compatibility of the
  exit area, D111); writing flasher-only pieces at run time with the code running from SDRAM
  meanwhile (a stall of every stock-region read for each erase; possible later); an all-erased
  apps file (it would wipe the stock region's audio script).

**Amendment, flash map 4** (*owner, 2026-12-18*): one apps area per phone, the one after the core
image; the second apps range goes to /data.
- **S75 and S68, now:** the range A1000000–A17FFFFF is no longer apps area: the data region starts at
  A1000000 (`boards/s75.toml`, `boards/s68.toml`, `map_version = 4`). With FW89's own disk
  (FLASHMAP_SINGLE) /data is 8 MiB larger; with the stock layout the 8 MiB stays unused, never
  written (`fw89_data.c` `writable()` lets the stock layout write only its volumes, which keep
  their fixed addresses).
- **An FW89 disk from map 3 grows, no reformat:** at mount, when the whole region identifies as
  nothing but the region from A1800000 on is FW89's FFS_0 disk and the head carries no volume
  label (`flashmap_grown_head()`), the head's blocks that aren't erased are erased and the mount
  formats them into the disk: sieffs formats any block on its way to its label, and since main's
  `285b3fee` any number of them is FW89's disk (`flashmap_identify`). A cut of power repeats it at
  the next start. Host tests: `test_flashmap` (`test_grown`) and `test_sieffs` (`test_grow`, both
  layouts, every file intact, the new space usable).
- **Pieces:** the stock region and the crash log no longer make a partition flasher only: FW89
  doesn't read the stock region at run time (D124) and the crash log is written only by the
  stock or at a crash. A partition is flasher only when it holds code (fw, or the image's tail
  in the apps region) or EELITE. The S75's apps area is all writable with a release image; the
  S68's (8 MiB partitions like the EL71) while the image fits partition 0.
- **EL71 and E71, later (option a):** they keep A1000000–A17FFFFF as apps until the release image
  of `sgold2-240x320` fits the 7.5 MiB fw region. Until then the image's tail is in partition 1
  with `apps_low`, so only A1000000–A17FFFFF is writable on the phone. **The switch:** when the
  release image fits 7.5 MiB (FFmpeg out of it, D111's order), the EL71/E71 maps go to map 4 like
  the S75, with the same growth of an existing disk.
- The kit's apps files follow: one per contiguous run, so one per phone on map 4.

**Amendment, SGOLD** (*owner, 2026-12-18*): the same rule on the SGOLD layouts
([hw/sgold-flash.md](hw/sgold-flash.md) facts 8 and 9).
- **Layout A** (S65, S66, SP65, CX65, CX70, M65, C65, C6V, C72, SL65): one apps run,
  1000000–17E0000 (7.875 MiB), on the stock layout and with FW89's disk alike. The S66's audio
  sectors 1180000–11C0000 are no longer reserved: every image carries the DSP stream and route
  (D111, the build fails without them), `sgold_ima.c` and `sgold_dsp.c` read only the embedded
  copies, and the only other readers were host tools reading a fullflash (checked 2026-12-18:
  no flash address in 1180000–11C0000 left in the firmware but the NOR guard's and the MMU
  table's). The MMU maps A1000000–A1FFFFFF and A0220000–A025FFFF uncached and writable at start
  (the CFI guard keeps EEFULL): the same addresses are apps area on one layout and a disk on the
  other, so the static table can't tell.
- **The SGOLD apps area runs cached** (*owner, 2026-12-18: "Cache SGOLD apps"*), as on the
  NewSGold. Once the storage has found the layout (and the disk is not the S66's old one), it
  calls `memprot_flash_cache()` for each apps run: the pages become read-only, write-back
  cached, a code bank like the NewSGold's fw and apps regions. The installer's writes then go
  the NewSGold's way (`one_block()`, the same code on both): `memprot_flash_open()` drops the
  block's D lines, remaps it uncached and writable and flushes the TLB, so no cached line
  covers the block while the driver polls its status; `memprot_flash_close()` maps it back
  cached read-only, drops its D lines again, invalidates the I-cache and drains the write
  buffer. The rest of the partition is not read meanwhile: the store refuses writes while a
  module is open, and `/app` reads take the store's lock. Both phones have the ARM926EJ-S, with
  the same cache operations (c7 c6 1, c7 c5 0, c7 c10 4). The crash log sector and the disk's
  runs stay uncached and writable (sieffs and the crash writer write there with status reads).
  The S66's old disk keeps the range uncached. Cost: one coarse table for the MiB the A run
  shares with the crash log, three on B (the MiBs it shares with the disk, the table and the
  crash log).
- Not measured in the emulator: its memory timing charges code from uncached NOR like cached
  code ([emu-gaps/2026-12-06-memory-timing-uncached-code-fetch.md](emu-gaps/2026-12-06-memory-timing-uncached-code-fetch.md));
  the phone benchmarks decide, with the 3 % rule as before.
- **Layouts B** (C75, ME75, CF75, CX75, M75, SK65): apps runs A0000–200000 and 220000–7E0000
  (7.25 MiB). The third run (FW89's body's end to the first stock FFS block) goes to FW89's
  disk and stays unused with the stock's volumes.
- `stock_volumes.py --check` compares the one run per layout and checks the disk
  (`disk_problems()`); `tools/sgold/full.py --after-run` allows the apps area's changes.
- Not chosen: keeping the audio sectors out (no reader left, 256 KiB of apps area lost); a B
  apps run after the body (it would share partitions with the body, flasher only, and the owner
  gave the range to /data).

## D115. The store: page records with commit words, every relocation kept

*2026-12-18, fw89-packages (D111 step 4).* `lib/appstore` (POSIX, host-tested under qemu-arm
and ASan, `test/host/tools/test_appstore.py`).

- A record starts on a 4 KiB page. Its first 1 KiB is a control region holding only the state
  words, each alone in a 16-byte 'A' half: the commit word at +0 and the dead word at +32. The
  header (`FW89APP2`) is at +1024 and the body follows it; header and body are programmed once,
  one call per 4 KiB page from the page's first byte, then read back and checked (CRC), then
  committed; a later write of the dead word retires it. This keeps the EL71's 1 KiB program
  regions (doc/hw/nor-flash.md fact 16) by construction: the control region stays in control
  mode, every other region gets one buffered program from its first byte. The host harness
  refuses any program the chip would refuse. (Owner, 2026-12-18: the first layout, `FW89APP1`,
  with the commit and dead words at +256/+260 in the header's region and the body at +512,
  installed through the flasher but every write on the phone failed with "programming region
  violation", so no uninstall worked on the EL71. The emulator didn't model program regions then,
  [fixed upstream](emu-gaps/README.md#fixed-upstream).) The S75, S68 and SGOLD chips (PRI 1.3) have
  no program regions (fact 19). A record without its commit word is free space after the next erase.
  The newest committed sequence number of a name wins. The host tests cut the power at every
  program and erase of installs, uninstalls, relinks and compactions.
- Every relocation is stored with its original addend (`struct srel`), so a record can be moved
  (compaction) or relinked without the .elf. (D133 replaces this with streams of the
  relocations a move or relink can change, format `FW89APP3`.) Variables and hot code have fixed virtual addresses
  in two windows (0x9F000000–0x9F7FFFFF data, 0x9F800000–0x9FFFFFFF hot), mapped while the
  module is open, so code in flash never needs patching when it runs.
- The core id is an FNV hash over the export names and addresses (with the console stand-ins);
  a record keeps the core id and every provider's sequence number it was linked against. A
  different one makes it stale; the first mount after a core update relinks every stale record
  (a new copy, the old one retired). An import gone or a structure out of range marks "needs
  rebuild" (the rest keep working); a missing provider "waiting for X", linked when it arrives.
- Uninstall writes the dead word; a record in a flasher-only piece can't be written, so a
  tombstone record (kind 5) in a writable piece hides it, and stays while it hides one. A
  relinked copy of a flasher-only record goes to a writable piece. Compaction moves the live
  records out of the window of whole blocks with the least live data and erases it, when an
  install doesn't fit otherwise.
- The store writes only while no installed module is open (read-while-write: the code runs from
  the partition being written); otherwise "Close X first". Hot code is copied to SDRAM when the
  module opens, or mapped from flash when memory is short (no eviction in v1). A second instance
  of an open module is refused.
- Nothing of the store is on a disk: its state is the records in NOR. Per-package files, when
  they come, go under `/data/fw89var/apps/<package>/` (D113).
- Not chosen: a separate journal or index block (one more thing to keep consistent through a
  power cut; the scan of page headers takes milliseconds); patching relocations in place (NOR
  can only clear bits); position-independent modules (GOT indirection on every call, D111's
  "direct calls").

## D116. The installer and the UI

*2026-12-18, fw89-packages (D111 step 4).*

- `fw89/system/store.h` is for FW89's own apps (Files, the terminal, Settings, Apps) and is not in
  the SDK's export table (only headers directly in `sdk/include/fw89/` are), so a package can't
  install or uninstall. Only the store's code calls `apps_area_program/erase`
  (`platform/apps_area.h`): each write opens the CFI driver's window (`hal_cfi_apps_open`) and
  the MMU's (`memprot_flash_open`: the block remapped uncached and writable, back to read-only
  cached after, its lines dropped) for one erase block, under the flash writers' lock
  (`fw89_data_hold`, on the S66 its storage's bus lock).
- The installer runs on the UI thread, synchronously (a progress screen is for later, when
  packages are large). A `.pkg89`'s bundle is its manifest's name;
  every `.elf` in it is installed, then its `share/` files as one resources record.
- `/app` is a read-only NuttX file system over the store (`fw89_appfs.c`, NuttX patch 0012):
  `/app/bin` (programs and UI apps, flat), `/app/lib`, `/app/share/<bundle>/`. The terminal finds
  `/app/bin` programs after its built-in commands. Files shows `/app` as a drive with the free
  space, offers Install on `.elf` and `.pkg89` files and Uninstall in `/app`.
- Apps (menu key 1) lists the installed UI apps; Settings → Apps opens the same app with
  `manage`: every package with its version, kind, sizes (record, code, hot code, variables), state,
  dependencies, whether it is open and whether it is flasher only, and Uninstall. Uninstalling an
  app takes its bundle's libraries nothing else uses; a library in use is refused.
- The store mounts when the UI starts (`fw89_store_start` in the app manager), so the relink
  after a core update happens before any package runs.
- Not chosen: an installer task with progress (later, when packages are large); packages
  allowed to install others (no use yet, and it would need a permission prompt D111 rules out).

**Amendment, FW89's own disk on every SGOLD phone** (*owner, 2026-12-18*): Erase drives,
until now the S66's (Cingular table only), makes FW89's disk on every SGOLD layout, from the
map's `SGOLD_DISK` (boardgen; the NOR guard gets its runs through `hal_cfi_sgold_disk`, only
once the storage found the layout). Kept on every layout: BCORE, the startup sector, EEFULL,
EELITE, FW89's body, the partition tables (A 800000–840000; B 200000–220000 and 800000–840000)
and the crash log (A 17E0000; B 7E0000).
- **Runs:** layout A, five runs, 139 sectors, 17.375 MiB: 20000–80000, A0000–220000 (EXIT
  included), 260000–800000, E00000–FE0000, 1800000–2000000. Layouts B (`b88`, `b72`, `b56`):
  40000–80000 and E00000–1FC0000, 144 sectors, 18 MiB; `sk65` also 2020000–4000000 (399
  sectors, 49.875 MiB; its two dies aren't writable by FW89's driver yet, so read-only).
- **Finding it:** the stock's volumes are gone, its table stays (kept): the map is the one
  whose disk's last run carries the FW89 tag and whose volumes the table lists.
- **The S66's old disk** (201 sectors, 25.125 MiB, the apps area's range too) is recognised by
  the tags in 1000000–17FFFFF, mounted read-write as before, without apps area; the crash log
  isn't armed in it. The user is told at start (toast) and by Erase drives' prompt; it is never
  converted silently. Erase drives then erases all 201 sectors and formats the new disk; a cut
  leaves a damaged disk (tags in the apps range with too few elsewhere, or a partial new disk),
  and Erase drives starts over.
- Not chosen: converting the old disk in place (sieffs has no shrink; the files would have to
  move through RAM or the card, and a cut would lose them); the old disk read-only (the owner
  chose read-write without apps area); 40000–80000 left out on B (stock code like A's
  20000–80000, which the owner put in A's disk; the SK65's 2000000–2020000, in no table entry,
  stays out).

## D117. SGOLD and SGOLD2 (NewSGold) images are the same wherever the hardware allows

*2026-12-18, owner, starting from the crash writer the SGOLD full image left out.*

**Decision:**
- every feature, service, log, diagnostic and safety mechanism of the SGOLD2 images is in the
  SGOLD images too (the flash exit log/crash writer first), unless the SGOLD hardware or its
  stock makes it impossible; each such exception is listed with its reason in
  [sgold-parity.md](sgold-parity.md);
- new work lands on both families together, or records why one family waits.

**Crash writer (2026-12-18):** the SGOLD flash images write D101's records into one 128 KiB crash
log sector of their own, outside every stock volume, BCORE, EELITE, EEFULL and FW89's windows:
17E0000 on layout A, 7E0000 on layouts B (not 820000, which shares the 2 MiB partition of FW89's
body; [hw/sgold-flash.md](hw/sgold-flash.md#crash-log)). The apps area (D114) leaves both alone.
Exceptions: no crash log on a pooled S66 (its disk has the sector) or in a RAM boot (as SGOLD2);
no turn-off record until SGOLD reads its PMIC's turn-off reason; no crash beep.

## D118. S65/S66 MIDI: the 0602's own synth with the Siemens bank, bundled at build time

*Owner, 2026-12-17: MIDI on the S66/S65 should use the Siemens instrument bank as the stock does,
not FW89's FM synth; preferably the stock's DSP synth, the bank bundled at build time from the
owner's fullflash like the DSP stream (D111: nothing read from the stock at run time); the FM
synth stays only for a phone whose dump lacks the bank.* Proposed by branch fw89-s66-midi.
*Owner, 2026-12-18: remove the FM synth entirely; SGOLD images are always built with the
Siemens bank.* (branch fw89-s66-midi-nofm) *Owner, 2026-12-18: keep the run-time NOR copy
removed; "I want any checks in the phone's flash gone": RAM-boot images bundle the bank, route
and DSP stream too.* (branch fw89-s66-midi-noflash)

- **Facts** ([hw/sgold-s66-dsp.md](hw/sgold-s66-dsp.md) "Stock MIDI"). The 0602 has a wavetable
  synth like the 0801's, with its own record format, start (the PCM set-up for 32 kHz) and
  download (command 33, one chunk per request). Its bank, a 0xD0E-word table and 0x1575 words of
  waves, is stored verbatim and is the same in every SGOLD stock checked (103 dumps).
- **Decision: drive the DSP synth the stock's way.** `lib/midi` writes the 0602's records
  (`MIDI_BANK_0602`), `platform/dsp/sgold_midi.c` follows the stock's start, download, frame
  and stop sequences, and `out_sgold.c` gives the player the `midi_*` ops, so MIDI files and
  Java's MIDI behave as on SGOLD2 (doc/audiod.md "MIDI"). In the emulator FW89's records for
  "Siemens mobile.mid" were the stock's, all 756, each within one 5 ms slot; at the stock's gain
  the capture's level was within 0.1 dB and its long-term spectrum the stock's (correlation
  1.000, every band within 0.1 dB).
- **The bank is bundled, never committed**: `tools/sgold/audio.py` adds it to the S66 resources
  it already embeds from `FW89_AUDIO_S66`/`FW89_FULLFLASH_S66` (SHA-256 checked, erased in the
  test controls like the other parts).
- **The bank is required at build time; the FM synth is gone.** `tools/sgold/audio.py` refuses
  to write the S66 resources header without a fullflash, so `tools/fw89.py build --board
  sgold-132x176` (with or without `--ram`) fails, naming `FW89_FULLFLASH_S66`, rather than make
  an image without the bank; the route and DSP stream are always embedded with it. Nothing reads
  audio data from the phone's flash at run time: the flash image's run-time NOR copy for
  bank-less builds and the RAM boot's reads of the stock's route, stream and bank (and the
  bank's SHA-256 check there) are gone. The storage's firmware-identity gate went too (D124). `platform/dsp/sgold_midi.c` does not compile without the bundled bank.
  `lib/midi`'s ARM FM synth (`pcm.c`), the `midi-arm` decoder and the player's ARM-synth track
  are removed: no other output used them (SGOLD2's `out_dsp.c` has had the `midi_*` ops since
  D75 and never reached them). An output without the `midi_*` ops has no MIDI (open fails with
  `-ENOTSUP`). Host
  builds and tests need no bank: `test/host/audio`'s fake output carries a fake table.
- **Beeps and tones over the synth** become notes on a 17th synth channel (`midi_player_tones`),
  on SGOLD2 too, which dropped them before.
- **CPU**, ARM busy time from the emulator's CGU trace of the idle waits, "Siemens mobile.mid",
  10 s while it plays (the idle Files screen before it in brackets):

  | Synth | 104 MHz cap | 26 MHz cap |
  | --- | ---: | ---: |
  | DSP synth (this) | 2.0 % (0.3 %) | 6.9 % (9.1 %) |
  | ARM FM synth (removed) | 24.4 % (0.3 %) | 100 %, "decoder overloaded" (8.6 %) |

- **Open:** the DSP synth was not measured on a phone; the speaker's level for MIDI is
  audiod's digital gain (command 28's first word), the stock's ringtone volume path was not
  traced; MIDI during a call is not handled specially (the 0602 path has no XRAM claim check).

## D119. SieGSM is a portable stack with a link-time port; FW89 implements it in platform/gsm and os/nuttx/siegsm

*Owner, 2026-12-18: SieGSM must be usable by other firmwares, built differently from FW89; a
clean API, FW89- and NuttX-specific code moved into FW89. Merged with the recommendations
below accepted.*

- **API 1.0** (`third_party/siegsm/doc/api.md`): `siegsm/siegsm.h` (version, `struct
  siegsm_config` of callbacks, `siegsm_init()` refusing another major version), public headers
  for layer 1, SIM, SMS, STK, CBCH, USSD and `siegsm/l23/`; the firmware supplies
  `siegsm/port/` (`os.h`, `log.h`, `l1hw.h`, `simhw.h`, `net.h`) as plain functions resolved at
  link time. `OSMO_PORT=inproc`, `SIEGSM_OSMO_PORT_DIR`, `SIEGSM_DEBUG`, `SIEGSM_RECEIVE_ONLY`.
- **FW89's side:** the TPU, RF, AFC and SIM drivers in `hal/`; the port in
  `platform/gsm/siegsm_*.c`; the NuttX/Osmocom glue in `os/nuttx/siegsm/` (lint allows NuttX
  includes only under `os/`). See [siegsm-port.md](siegsm-port.md).
- **Independence is checked:** SieGSM's `tools/check_independent.sh` builds and runs its tests
  with every FW89/NuttX header replaced by `#error`.
- **Accepted recommendations** (api.md §10): Q1 threaded in 1.0, `siegsm_step()` in 1.1;
  Q2 `osmo_l23_*` names kept until 2.0; Q3 libosmocore's tun API kept until 2.0; Q4 layer 1
  stays in SieGSM, drivers in the firmware; Q5 `test/emu` stays in SieGSM until the branches
  editing it land, then moves to FW89; Q6 the `telephony:` report lines stay in 1.0; Q7 the DSP
  reset hook is shaped once the DSP hang-recovery work reports (a minor version).

## D120. The S66 and S65 charge as their stock does; a supply that charges nothing keeps the alerts

*2026-12-18, the fw89-s66-charge branch; owner decision S3 of 2026-12-17. Numbered after
main's D117 and D118.*

**Context:** FW89 never charged on the S66, the owner's phone. The S66 stock's charging, traced in
Ghidra and in the emulator with its charger ([hw/sgold-s66-charging.md](hw/sgold-s66-charging.md)),
is the EL71's battery process with another regulator, another pulse length and a pause that ends
the charge; its PMIC writes are the S75's single write; the PMB8875 has PM_INT on its own VIC line.
Separately, `policy_sample()` treated every supply that wasn't a fault as powering the phone, so a
PC's USB port or a paused charger turned off the low and empty alerts and the switch-off.

**Decision:**
- **One machine, two forms.** charge.c keeps the EL71's states, window, deadline, guard and
  corrections; `CHARGE_FORM_S66` swaps in the S66's start, regulator paths, pulse timing and the
  pause's end (facts 11, 13–15). The pulse length is board data (`charge_pulse_ms`: S66 100 ms,
  S65 102 ms) from `R65_CHARGE`, which `tools/re/stock_charging.py --check` holds to every SGOLD
  dump.
- **Enabled on the S66 and S65 only** (`R65_CHARGE_ENABLED`). The other twelve SGOLD stocks run the
  same code with the same numbers, but FW89's PMIC access, GPIO 44 and temperature path haven't run
  on them; their supply stays "unsupported" (inhibited) until each is checked.
- **The temperature comes from the stock's table, embedded at build time** (`tools/sgold/ntc.py`,
  from `FW89_FULLFLASH_S66`, SHA-256 checked): FW89's image overwrites the stock's copy. An image
  built without it never charges. *D124: such an image no longer builds.*
- **SGOLD powerd's supervision is its own file** (`src/sgold_charge.c`) with a copy of powerd.c's
  sampler, not a shared module: powerd.c is being changed on fw89-var and other branches, and the
  SGOLD powerd has no gauge, alerts or charge-only mode yet.
- **S3:** `inhibited` counts as no charger for the gauge, the alerts and the switch-off on every
  phone (`GAUGE_FAULT`, `charging` false), as a fault already did.
- **Kept from D98:** the guard in every state (the stock's runs only in state 1), stale readings
  pause, a refused write is a fault, USB is refused.

**Alternatives:**
- A separate S66 state machine: rejected; the states and safety checks are the same code, and a
  second copy would drift.
- Enabling every SGOLD board from the extractor's data: rejected until each phone's PMIC access
  runs once in the emulator or on hardware.
- Reading the NTC table from the stock region as the EL71 does: the S66's image has no stock
  region that keeps it.
- The pause through WAIT with the restart condition (`hold`) instead of a new state: same
  behaviour (H < 4000 to start again), no new state for the UI.
- Pulses starting in the on phase (FW89's tick) instead of the stock's off phase: kept; the first
  period differs by one pulse, the timing after it is the stock's.

**Not done:** the S66's own AMC ring (FW89 uses the EL71's slots), charge-only mode, the low and
empty alerts on SGOLD powerd, the S66's USB.

## D121. Charging with the radio on regulates on an in-pulse L; an in-pulse limit on every phone

*2026-12-18, the fw89-s66-charge branch, after the E71 tester's log of the same day; not yet
bench-checked. Amends D107.*

**Context:** On an E71 (hwid 413, build ab50356e) charging with GSM on, the duty rose
20 → 40 → 60 → 80 → 94 in 20 s while H rose 3957 → 4273 mV, and the PMIC switched the phone off
(`Overvoltage_VBATT` at the next start). D107 samples densely in every mode, so FW89's L is a
rested sample even with layer 1 running, where the stock converts once per paging block and its L
at a high duty is mostly a sample in a pulse
([hw/charging-overvoltage.md](hw/charging-overvoltage.md)). The EL71 stock reads nothing in a pulse
apart from the cap at 95 with H ≥ 4100 (fact 37); the S66 stock lowers the duty 5 a check with H
above 4280 (A0AA69BC, [hw/sgold-s66-charging.md](hw/sgold-s66-charging.md)).

**Decision:**
- with layer 1 running (`telephony_radio_on()`), the check's L is the cycle's lowest sample taken
  in a pulse, when the cycle has one: the stock's camped L at the duties where it matters, until
  the paging-block schedule of D107 is done. It ends charges earlier (as the stock does camped);
- on both forms an in-pulse limit after the regulator: H above 4250 mV (the stock's guard level)
  stops the duty rising, above 4280 lowers it 5 a check (the S66 stock's rule), above 4350 by
  H − 4280, at least 20. A duty at 20 or below is "full", as the stock's own end; the charge starts
  again by the usual restart. Each check it acts on logs `powerd: charge peak limit=hold|back-off|hard
  high=… duty a>b` on the console and in the charge log;
- a new AMC rate starts a new cycle, so the first slow cycle after "full" holds no sample from
  the last pulses (the E71 log showed high=4342 at code 0 for 30 s after full).

**Alternatives:** a duty cap while the radio is on (the stock has none); stopping on the PMIC's
battery-overvoltage event (D107 keeps the stock's "log only"); the limit on H alone without the
in-pulse L (it would not have acted before 4273 mV in this log, and the trip came in the next
5 s).

**Consequences:** with the radio on FW89 charges more slowly near the top and may stop at a lower
voltage, then restart; in charge-only mode nothing changes below 4250 mV in a pulse. The PMIC's
VBATT overvoltage threshold is not known (the D1094 documentation FW89 has names the bit only);
FW89 has seen 4426 mV in a pulse without a trip and trips with in-pulse peaks it may not sample.

**Amendment (owner, 2026-12-18): the level shown rises while charging; reporting only.** Amends
D107's gauge rules for what the user sees, on SGOLD2 and SGOLD alike (D117). The stock's gauge
holds the plug-in level until "full" (hw/battery.md facts 40–45); on the E71 that showed 68 % for
25 minutes of charging. The owner asked for a rising level, "but this should be a reporting-only
change".
- **What changes:** only the level shown: `percent` in the battery status and events (status
  bar, charging screen, `powerd: battery … percent=`). `capacity=`, the gauge's state, the
  alerts and the switch-off (they read the gauge's level), the regulation, "full", the restart and
  the charge log are unchanged.
- **The estimate** (`services/powerd/src/display.c`): with a supply that charges, from the
  plug-in level it rises toward a target, at most 2 % a minute at duty 100 (scaled by the duty;
  about 1.2 C on a 1000 mAh pack, above what the chargers deliver, so the evidence, not the rate,
  decides). The target is the curve's level of L − 200 mV (L, the rested sample, sat 224 mV above
  the resting voltage at the E71's plug-in), and on the pulsed path below the cap of 95 the duty's
  taper, 90 at the cap to 99 at duty 20 (the stock's own "full"): the duty falls as the battery
  takes less current, which is the constant-voltage phase. It never falls while plugged, stays at
  99 or below until "full", and is 100 at "full". A supply that charges nothing (inhibited, a
  fault) shows the gauge.
- **Unplugged:** never rising; the estimate is held while the voltage's own level is at least as
  high, never below the gauge, so no level above the battery's real one.
- **Alternatives:** coulomb counting from duty × time (FW89 can't measure the code-5 current,
  which is the charger's and the pack's), the curve of L alone (98 % within minutes in pulses,
  the old D99 jump), raising the gauge's capacity (changes the alerts and the stock's state).
- **With it, fixed:** a charger plugged or unplugged no longer resets the gauge (powerd called
  `gauge_reset()` on every charger change, so the capacity started again from the voltage: the
  E71's `capacity=100` at unplug after 25 minutes at 68 %, from the 4150 mV just after charging);
  the gauge keeps its capacity across the plug as the stock does (facts 42, 44).

## D122. AAC-LC synthesis as DSP jobs, automatic, like MP3 (D108)

*2026-12-18, requested by the owner; emulator-tested, not yet measured on hardware.*

**Decision:**
- `aac-dsp` (ADTS) and `m4a-dsp` (MP4) are Helix (codec-helix 714eff8, `AACSetDsp()`) with one
  DSP job per frame and channel element: dequantization (values up to 255, larger ones as
  patches) or Helix's coefficients, mid/side and intensity stereo, TNS, the IMDCT (DCT-IV as an
  FFT), windowing (sine and KBD, every window sequence) and the overlap. Only the bitstream and
  the Huffman decoding stay on the ARM. They are the automatic AAC-LC backends wherever the DSP
  takes FW89 code (EL71, E71, S75, S68), for files and video soundtracks
  ([aac-dsp.md](aac-dsp.md)).
- HE-AAC (SBR, PS) and ADIF stay on PacketVideo (D106). FW89's earlier AAC DSP transforms (the
  partial IMDCT commands) are deleted.
- The job program shares the codec overlay with FLAC and MP3 and runs from MP3's worker in the
  0801 stream's idle loop ([hw/dsp-memory-map.md](hw/dsp-memory-map.md) fact 39). One driver
  ([platform/dsp/synth.c](../platform/dsp/synth.c)) serves both codecs: the worker, the tables'
  owner, the state's cookie, refusals and retries.
- Direct output with a flat EQ as for MP3, each frame as two halves of 512 frames; the second
  half is the worker's APPEND mode, with no second job. Video feeds take the readback path, as
  for MP3 (owner, 2026-12-18, D108).
- The GPRS and traffic-channel behaviour, the late-reply retry, and the fallbacks are MP3's
  (D108): a refused job is synthesized on the ARM by the C model, a frame whose readiness probe
  fails and the 16 after it go through Helix's own synthesis.
- The DSP's PCM is bit-exact with the C model `aac_synth.c` (Teakra, emulator), which keeps
  within 6 LSB of Helix's PCM (the test allows 8) and at 78.5–79.0 dB against FFmpeg (Helix
  86.6–90.4 dB): Q15 twiddles and windows and a 16-bit overlap, where the DSP's 36-bit
  accumulators and its memory leave no room for wider ones. The owner asked for bit-exact or
  bounded error; bounded error was chosen.
- ARM load, for the record (EL71 emulator, debug image, GSM off; `cpu-info` running time over
  12 s of a 20 s stereo stream; the emulator's ARM is 2–3 times the phone's, so only the ratios
  carry over; one run each, about ±1 point). Direct output halves Helix's ARM time and matches
  PacketVideo's; a non-flat EQ costs more than Helix alone, as the EQ and the readback add to
  the decode:

  | file | m4a-dsp, flat EQ (direct) | m4a-dsp, EQ (readback) | helix-m4a (ARM) | pvaac (DSP) |
  |---|---|---|---|---|
  | 48 kbit/s, 22.05 kHz | 5 % | 14 % | 10 % | 4 % |
  | 64 kbit/s, 44.1 kHz | 6 % | 13 % | 10 % | 6 % |
  | 128 kbit/s, 44.1 kHz | 8 % | 15 % | 11 % | 8 % |
  | 256 kbit/s, 44.1 kHz | 10 % | 17 % | 12 % | 10 % |

  A video soundtrack (`video_bench.py` m4v-qvga-aac.mp4, 96 kbit/s stereo, 10 s): ARM busy
  8254 ms with aac-dsp's jobs (343 frames on the DSP) and 7753 ms with `audio.dsp_decoders = 0`;
  an earlier pair gave 8212 and 8130 ms. Within the run-to-run spread the jobs save nothing
  under video: the readback path and the waits cost what the synthesis saved. Not changed here;
  to measure on the phone before video's choice is revisited.

## D123. DSP hang recovery

*Owner, 2026-12-17: recover a hung DSP instead of leaving audio and GSM dead until a restart.
Implemented 2026-12-18; emulator-tested, not yet seen on hardware.*

Before this, a DSP that stopped answering stayed in use: a pipe timeout left `dsp.state` at 0, a
timed-out PW_DOWN was logged as "refused" and the clock gated, the gated wake-up only retried
READ_DSP (never a reset), and the codecs' failure latches (FLAC off, MP3 off, FIR off) stayed set
until the next start (host probe of `platform/dsp/manager.c` at d0a35062).

**Decision:**
- **When the DSP counts as hung** (`platform/dsp/manager.c`): `DSP_HANG_TIMEOUTS` (3) commands in
  a row unanswered (a slot that never frees or a flag the DSP never clears; any answer, also a
  rejection or the frame interrupt's command being taken, resets the count; the READ_DSP checks of
  the boot and the wake-up don't count, they judge themselves); the frame interrupt's command
  unanswered for 3 command timeouts (60 ms; layer 1 sends nothing more on the pipe meanwhile, so
  it is one long wait, not a count); no answer after the gated clock comes back; PW_DOWN not
  answered at all (no longer taken for a refusal).
- **What is logged:** two `hal_log` lines at the hang, from any context: `dsp: hung (<why>): <n>
  unanswered in a row, last command <id> on pipe <p> (<which wait>)` and `dsp: at the hang pcm=
  direct= midi= codec=<FW89 command in flight> holds= gated= l1 xram=<claims> staging=<claims>`;
  then `dsp: restarted after hang (<why>) in <us> us, restart <n>` or `dsp: restart after hang
  (<why>) failed (<err>): the DSP stays off`. They reach `/data/fw89var/logs/dmesg.log` as
  every console line does (D101). `fw89 dsp-info` adds `dsp-info: hang hung= hangs= restarts= reason=`.
- **Meanwhile:** threads' DSP commands fail at once (-EIO), the frame interrupt's are busy
  (-EBUSY, `dsp_irq_pending()` true), the codec groups and FW89's chaining stop.
- **Recovery** at the next power hold or command (also the gated wake-up's failure): the pipe
  locks taken once (commands already sent end), the slots freed, then reset and the whole stream
  again (`boot(true)`: records, BRANCH, READ_DSP). Not FAST: FAST restores what PW_DOWN saved
  (bsp `rom/dsp/0801.md`, boot record 5), and a hung DSP saved nothing; the records also restore
  FW89's words over the stream's idle loop. A boot that fails leaves the DSP refused, as one that
  fails at start.
- **What a restart resets** (the stream's start code cleared FW89's P-RAM and the stock players'
  state): `dsp_restart_count()` goes up and the users compare. FW89's codecs forget their code,
  tables, overlay and failure latches at their next use, under the codec lock
  (`dsp_codecs_sync()`; FLAC is loaded again then, not in the recovery, so no codec command runs
  during it). The PCM player sets itself up again in the writer's thread: ring empty, route
  closed and opened (the DSP's graph went with the restart), the next blocks prime and start it.
  A writer that waits a second for a block request pings the DSP (`dsp_check()`), which marks and
  restarts a hung one, so playback that sends no commands is noticed too. MP3's direct output
  answers -EIO (its FIFO is gone) and audiod goes on through the ring from the same position;
  MIDI answers -EIO and audiod's track pauses (its waves would have to be downloaded again).
- **Layer 1** shares the DSP: `dsp_on_restart(fn, ctx)` (`platform/dsp.h`, one subscriber) calls
  `fn(ctx, DSP_EVENT_HUNG, why)` at the hang from any context (also the frame interrupt: a note
  only), `DSP_EVENT_RESTARTED` after the boot in the thread that made it with no DSP lock held, and
  `DSP_EVENT_DEAD` when it failed. services/telephony subscribes, and its status thread restarts
  layer 1 as `fw89 radio off` and `on` do (`l1_radio()`), from FW89's side: SieGSM is unchanged.
  Layer 1's set-up on the DSP (decoders, modulator, scaling) is sent again, it synchronises and
  camps again; a call it carried drops, and the stop detaches from the network first (up to 3 s,
  as GSM off). Lines: `telephony: dsp <hung|restarted> (<why>), layer 1 restarts` and `telephony:
  layer 1 restarted after the DSP's: off <err> on <err>`.
- **Tests:** test/host/platform/test_dsp.c runs the manager, FLAC, MP3 and FIR drivers over a fake
  DSP that stops answering (the three detections, the PW_DOWN and wake-up cases, no false hang
  with answers in between, the restart by reset and records, the latch cleared, a boot that
  fails). `fw89 dsp-hang` (debug images) writes `dint; brr P:00C6` over the idle loop's first
  words with WRITE_PROG, so the DSP serves no interrupt again: test/emu/dsp_hang_test.py plays a
  WAV, hangs the DSP, and checks the restart, the rest of the track, layer 1 back on the cell, and
  the lines in dmesg.log.

## D124. No run-time reads of the phone's firmware; stock data is bundled into every image

*Owner, 2026-12-18: "No reads from the phone's FIRMWARE" on SGOLD2 too, reads from the phone's
EEPROM are fine; S65/S66 RAM boot: "I want any checks in the phone's flash gone", and the
storage's firmware-identity gate goes (option b). Branch fw89-noflash-reads.* Extends D118 to
every phone; amends D12, D19, D75, D84, D85, D105 and D110 where they read the stock region or
the stock firmware at run time.

- **Bundled at build time, never read from the phone:** every fw89 image and RAM payload
  carries the phone's stock data, from `FW89_FULLFLASH_<PHONE>` (or `FW89_AUDIO_<PHONE>`), checked
  against the accepted hashes when it is built: on SGOLD2 the DSP stream (`tools/dsp_bundle.py`,
  D12) and an index of the temperature (NTC) table, the audio routing script, the MIDI bank and the
  SRT tones (`tools/embedded_audio.py`, read through `dsp_bundled_entry()` in
  `platform/dsp/stream.c`); on the S65/S66 the route, stream and bank (`tools/sgold/audio.py`,
  D118) and the NTC table (`tools/sgold/ntc.py`). A build without a fullflash for each phone of
  the image fails, naming the variable; host builds and tests carry no stock data.
- **Removed:** the run-time reads of FW89's stock region for the MIDI bank, audio script, SRT
  tones and NTC table; the RAM-boot scans of the stock firmware for the bank, the script and the
  NTC table; the run-time SHA-256 checks of the bank, script, NTC tables and the S66 route (the
  build checks them); `mkram --base` and the RAM payload's audio-script placeholder (D85); the
  `--stock-midi-bank` need for MIDI (the flag still writes the stock region, which nothing reads
  at run time any more; the install tools keep writing that region).
- **S65/S66 storage:** no firmware-identity gate. The audio/calibration check that disabled an
  S66's storage, and the RAM boot's check of the stream before mounting the stock volumes, are
  gone; writing is gated by the layout check alone (D110: the stock partition table must list
  exactly the map's blocks, none in FW89's windows). The battery calibration is still read from
  EELITE (EEPROM) before the storage mounts.
- **Still read at run time, by design:** EEPROM (EELITE/EEFULL: battery and temperature
  calibration, GSM/RF calibration, the boot key for the bootcore's service hook), the stock FFS
  volumes (the user's data), the SGOLD bootcore's model string at A0000210 (board detection;
  the bootcore is never replaced), the EBU's flash samples at start (bus timing, contents
  unused), and on the S65/S66 the stock partition table D110 checks (the layout gate itself).

## D125. A drive whose last format was cut: read-only, and the user decides

*Owner, 2026-12-18, after the D113 work found the one limit of its identify rule: a volume whose
whole format a cut stopped is accepted, and sieffs mounts it "not formatted", read only. Branch
fw89-cut-format.* Amends D113 and D68's "only an entirely erased region is formatted
automatically"; nothing about it changes.

**Decision:**
- Such a drive stays mounted read-only, empty, as before. Once a boot, after the UI is up (past
  the boot screen and the PIN, over at most "Battery low"), the UI asks about each drive in that
  state, one question each, in plain words: its last format was interrupted (for example by a
  power loss), it is read-only for now, and formatting makes it usable but erases whatever it
  holds. Buttons: **Format** and **Not now**.
- **Format** finishes the format through sieffs's own format path (the same mount again with
  `format`) and mounts the drive read-write. **Not now** leaves it read-only until the next boot.
- Settings > Storage shows a "Finish format" row while such a drive exists; it asks the
  same question again.
- Every drive FW89 mounts: /data, /cache and /config, the stock's volumes or FW89's own, on
  SGOLD2 and SGOLD alike (D117). A drive mounted read-only for another reason (a shared or
  protected partition, an unknown flash, a RAM boot's read-only volumes) is not offered: nothing
  could format it.
- FW89 never formats a stock volume without the user's yes.
- The console and dmesg.log have one line per drive found and one per decision:
  `storage: /cache: its last format was interrupted, read-only until formatted`;
  `ui: /cache: the user chose not to format it now, read-only` or
  `ui: /cache: the user chose to format it`, then
  `storage: /cache: formatted on the user's yes, read-write` (or `storage: /cache: FAIL format
  <errno>[, read-only again]`).

**Implementation:**
- sieffs's NuttX glue (patch 0005) sets `statfs()`'s `f_fsid.val[0]` to 1 while a volume's blocks
  hold no file system, and the mount line says `not formatted, read only` (no longer `READ ONLY
  (damaged)`) for one. On SGOLD, a writable mount of such a volume no longer fails with `EROFS`
  (patch 0010): it holds nothing, and sieffs keeps it read-only.
- `fw89_storage_cut.c` (board code, both families) notes each drive after its mount, with the
  mount's options; `fw89_storage_cut()` lists them and `fw89_storage_format_cut()` unmounts the
  drive, mounts it with the same options and `format`, and on failure mounts it as it was
  (`platform/sgold_storage.h`; weak stubs elsewhere). A drive in use is not formatted (`EBUSY`).
- The question is `ui/port/sgold_format.c`'s, drawn like Erase drives' screens on the UI thread
  (the format runs in a thread while the UI beats its watchdog). Settings sees the drives through
  `fw89_interrupted_drives()` (SDK 0.46) and asks with `fw89_app_start("storage-format")`.
- **Limit, SGOLD:** sieffs's SGOLD mount takes a volume as not formatted only when every block is
  erased-and-labelled or on its way (no block formatted yet). A cut later in a format, with some
  blocks already formatted, fails that mount, and blank blocks fail the S65/S66's map check: the
  storage counts as damaged, and the S66's Erase drives setup asks the user instead (D110). A
  sieffs change would bring those to the question too.
- **Tests:** test/emu/cut_format_test.py on EL71, S75 and S66: a fullflash copy with /cache's
  format cut; the question at boot (golden `cut-format-found`), Not now, the Settings row, Format
  (golden `cut-format-done`), and after a reset /cache mounted formatted with no question. FW89's
  own /data with its format cut was checked the same way on the EL71 (asked at boot, Format, 28
  records after a reset).

## D126. A start's readings don't decide the session; a supply is reported after the stock's settle time

*2026-12-18, the fw89-gauge branch, after the owner's EL71 logs of 2026-12-07 (builds 5f45e4c0
and b4c54023); not yet bench-checked. Amends D107 and D121's amendment.*

**Context:** after a PMIC watchdog switch-off the EL71 started with 3600 mV unloaded and 3440 mV
under the screen (the sessions around it read 3777–3902): the first reading seeded the gauge's
capacity at 3, the low alert came with it, and the capacity, which only falls (D107), stayed near
0 with the charger in. While charging the level shown alternated 99/80 and 0/4 between readings
and checks. Taking a plug out showed "usb" and "none" in the same millisecond. A "full" check line
showed H 4332 mV with "peak limit=back-off". See [powerd.md](powerd.md), "The start's readings".

**Decision:**
- a fresh start's first 5 readings without a supply can raise the anchor, the estimate and the
  capacity to their median, never lower them; no low alert while they are taken; the start's
  `battery-low-at-start` switch-off needs their median at or below `start_min_mv` (the stock's
  GetAkku(0, 3) is a cycle's mean, charging.md fact 23), not one reading;
- the first readings log their ADC codes;
- the level shown after a charging check is the same estimate as a reading's; a held level at a
  plug-in starts at most at the voltage's level before the plug;
- a charger or USB supply is reported after it has held 397 ms, the stock's 86 ticks
  (charging.md fact 76), its going at once; in powerd and the SGOLD powerd;
- the in-pulse limit is logged only when it lowers the regulator's duty (at 03:03:14 L 4262 mV
  took the regulator from 64 to 2, "full", within one check; H 4332 mV was that check's peak and
  stayed on the "full" lines because the AMC runs every 30 s once full, fact 69).

**Alternatives:** a hold on the low alert alone (the capacity would still be seeded low); a
start's readings at the AMC's rate (the start would wait for the sampler thread); a settle time on
removal too (the stock reports it at once, and charge-only mode switches off on it).

**Consequences:** a start with a really low battery switches off about 1.6 s later than before; a
plugged charger is seen about 0.4 s later. A start whose readings stay low for longer than 10 s
(the owner's 02:53 session) still shows a low level and its alert: the readings, not the gauge,
were low there; the cause (an extra load or resistance without charge current, a re-seated
battery or a load left on by the reset) isn't settled; the new start lines will tell.

**Proposed, not decided (the owner's): keeping the gauge across a restart.** Each start seeds the
capacity from its first readings, and "only falls" carries a bad one through the session. Two
ways to keep it, either checked against the first readings (kept only if the voltage's level is
within, say, 15 points of it, else seeded as now):
- **RAM across a reset:** the capacity, the offsets and a magic number in a noinit area of the
  internal SRAM, read at start. It covers a watchdog or software reset, not a PMIC switch-off
  (watchdog-max is one: the supplies go). Unknown which blocks a real SCU reset clears
  ([hw/watchdog.md](hw/watchdog.md) fact 26); needs a hardware check.
- **/data at shutdown (or the EEPROM's spare block):** the capacity and the time with the sync of
  a switch-off, and every few minutes while running, so it survives a switch-off; the age of the
  record and the RTC decide whether it is used. A flash write per record (the charge log already
  writes). The stock keeps RamCap in RAM only (battery.md fact 18) and starts from the voltage.

## D127. powerd above every thread but the watchdog's; its file writes in a thread at 80

*Owner, 2026-12-18, approved as a task item ("give powerd a higher priority than every other FW89
thread, so no busy thread can starve its watchdog heartbeat"). Branch fw89-main-failures. D126 is
the gauge branch's.* Amends D34's watchdog policy (its clients and their priorities).

**Why:** every FW89 thread runs under SCHED_FIFO without time slices (`CONFIG_RR_INTERVAL=0`), and
powerd shared the UI's and the console's priority, 100. A thread at 100 that keeps the CPU held
powerd off until its 10 s heartbeat ran out and the watchdog switched the phone off: filling /data
runs sieffs's free-space search for 10.4 s on the EL71 and 10.2 s on the S75 without a wait
(measured on main), which is why ramboot-stock failed on the S75 and S68.

**Decision:**
- powerd's threads (`powerd`, and `battery`, its charging sampler; the S65/S66's monitor and
  sampler alike) run at **215**: above every FW89 thread but the watchdog's (220, which only checks
  heartbeats and must stay on top), and above the pager (210), input and the charger (200), audiod
  (150–180), the telephony stack and layer 1 (120) and everything at 100 or below. The start-up
  threads at 240 and 241 (board init, the display's start) end before powerd starts.
- At that priority powerd does no long work. Its loop's work is short: ADC readings, PMIC and
  backlight writes, bus messages. Its file I/O moves to **`powerd-io` at 80**, the level of the
  background writers (the Files app's jobs, D111's installs): the charging log's lines (queued, 16
  deep; a full queue drops lines and the next line says how many) and the settings' saves. The
  three power settings live in memory, read once at start; a change holds at once and its save
  follows. powerd no longer waits on the file system, which another thread may hold for seconds.
- The switch-off and the restart wait up to 2 s for `powerd-io`, then write the system log and
  sync at powerd's priority: the phone is going off, and nothing should hold up the sync.
- `fw89 wdt` lists each watchdog client's longest gap between heartbeats (`fw89 wdt reset`
  clears them), so tests bound powerd's gaps, not only its 10 s timeout.
- The console's `fw89 fs` commands run at **80**, the background writers' level, so a fill never
  holds off the UI (100, same priority, no time slices: the S68's RAM-boot fills cost the UI its
  20 s heartbeat). `fw89 fs -p PRIO ...` runs one at another priority: disk-fill fills /data at the
  UI's 100 on purpose, to hold powerd's heartbeat to a busy thread at that level.

**Left as it is:** NuttX here has no priority inheritance (`CONFIG_PRIORITY_INHERITANCE` off).
powerd still takes locks that lower threads hold briefly (the bus, the PMIC's I2C, the console's
stdout, the backlight): a thread below 100 preempted while holding one by a busy thread at 100
could still hold powerd up. None is held across file I/O; turning inheritance on is a separate
change.

**Tests:** `test/emu/disk_fill_test.py` (emu_test disk-fill): on the EL71, the debug image on the
phone's stock FFS, `fw89 fs -p 100 fill` until /data refuses a file, then a file larger than /data,
with powerd's longest gap under 2.5 s; on the S66, an OBEX push larger than /data into obexd (100),
then a key still answers. Both fail on any `wdt:` missed, late or lapsed line. ramboot-stock passes
on the EL71, S75 and S68.

## D128. The cable's port takes the stock's speed change, and always finds its way back to 115200

*Owner, 2026-12-18: OBEX over the cable faster than 115200, negotiated when a connection opens;
the stock's mechanism with its answers and timing; only speeds the USART makes within tolerance;
back to 115200 when the session ends, on a cable change and when nothing valid arrives a few
seconds after a switch; both families (D117). Branch fw89-obex-speed.* Extends D71's transport,
which ran at 115200 only. Stock facts: [hw/usart-speed.md](hw/usart-speed.md); FW89's behaviour and dividers:
[obex.md](obex.md#speed).

**Decision:**
- **`AT+IPR` as on the stock**, with the stock's family list: NewSGold up to 921600, SGOLD up to
  460800, without any speed whose divider error at FW89's clock is over 1 % (none is: at most
  0.10 %, at 921600). *Amended by D129:* one list for both families, with faster speeds. The
  answer goes out at the old speed, and the port switches once it has
  drained (40 ms). `AT+IPR?` reports the speed, 0 for the start speed. `ATZ` and `AT&F` keep it.
- **The BFB speed frame** (BFB mode exists only on FW89: on the stock `AT^SBFB=1` is BFC) is
  accepted for the same speeds. node-sie-serial's codes 230000 and 460000 ask for 230400 and
  460800. The acknowledgement repeats the request, which is the form node-sie-serial checks.
- **Back to 115200** whenever the stock goes back to autobauding: on the `+++` escape, on
  `AT^SQWE=0` from mode 2, on a cable change (`^SQWE: 2` as on the stock; the SGOLD2 images poll
  the accessory lines every 0.5 s while away from 115200), on a restart, on `AT+IPR=0`, and on
  `at^sbfb=0`. Also, where the stock has no way back: **when input makes no sense within 3 s**.
  This applies right after the switch and again whenever input comes after a quiet spell. A
  quiet port keeps its speed, so an idle session isn't cut. "Sense" is an AT line, a printable
  console line, a BFB frame, or an OBEX request the server neither calls bad (C0) nor leaves
  unimplemented (D1). So a PC tool that crashed and starts over at 115200, or a terminal opened
  at the wrong speed, gets the console back without a cable change.
- **Not stored:** a restart always starts at 115200, as on the stock.

**Why:** with the 3 s rule the debug console is never stranded, even on the SGOLD images, which
can't see the cable yet ([sgold-parity.md](sgold-parity.md) P12). Matching the stock's answers
means the PC tools written for the stock phones negotiate with FW89 unchanged. sieobex
(branch speed-negotiation) uses `AT+IPR` on stock SGOLD and NewSGold phones too, and on FW89 it
can step down after a failure because FW89 comes back.

**Implementation:** lib/obex's link (the commands, the switch after the answer, the 3 s rule,
`obex_link_unplugged()`), obexd (the list by chip, termios, the cable poll),
pmb887x_serial.c (TCGETS/TCSETS with the speed, drained first, refused beyond 2 %),
`hal_usart0_set_baud()`. Tests: test/host/lib/test_obex.c (`test_link_speed`),
test/emu/obex_speed_test.py on the EL71 and S66 (`emu_test obex-speed`). The emulator ignores the
host side's speed, so a wrong speed is tested on the host only
([emu-gaps/2026-12-18-host-serial-speed-not-modelled.md](emu-gaps/2026-12-18-host-serial-speed-not-modelled.md)).

## D129. The cable's port offers speeds above 921600, the same list on both families

*Owner, 2026-12-18: stock phones and service tools go faster than 921600 (1228800, 1600000);
find what the stock offers and offer the rates the USART makes at FW89's clock through the stock's
mechanism, with the same answers and fallback.* Amends D128's list.

**Decision:**
- **`AT+IPR=?` lists** the stock NewSGold list (1200 to 921600), then 1228800, 1500000, 1625000,
  2000000, 3000000 and 3250000, **on both families**, less any speed the USART can't make within
  1 % at the running clock (none at 52 MHz: at most 0.10 %). Everything else stays as D128 says:
  the same answers, the switch after the answer, the same ways back to 115200, the BFB speed frame
  for the same speeds.
- **No stock path is copied for these speeds**, because there is none: AT, BFC and the CMUX all go
  through one code table that ends at 921600, and the bootcore's service table too
  ([hw/usart-speed.md](hw/usart-speed.md) facts 17-25). `AT+IPR` is the mechanism; only the list
  is longer.

**Why:** the faster speeds are the ones USB serial adapters make: an FT232R 1500000, 2000000 and
3000000 exactly, a PL2303 1228800 and 1625000 (the owner's EL71 cable ran 1625000); 3250000 is
the USART's ceiling at 52 MHz (BG 0, FDV 0). A client that knows only the stock's list never asks
for them. On the S66 the stock stops at 460800 because of its 26 MHz clock and its list, not the
USART; FW89's clock makes the same rates on both chips (D117), and a client stepping down after a
failure needs the speeds in between. Whether FW89's receive path keeps up at 2 and 3 MBd on a
real phone is open: the emulator doesn't pace the host side, and a client that loses bytes
there falls back (FW89 after 3 s, sieobex to the next speed down).

**Implementation:** obexd's `speed_list` and `pick_speeds()`; test/emu/obex_speed_test.py
expects the list on both boards and negotiates 3250000; sieobex's `tests/hw` scripts check it on
a cable.

## D130. The RF transceiver is chosen from the phone's calibration, not its model

*Task fw89-e71-rf, 2026-12-18: the E71 found no network because FW89 drove its Bright 6PLA with
HD155153NP telegrams; the brief asked for a driver chosen by detection, as the stock does, so
that an EL71 with a Bright chip or an E71 with an HD155153NP works too (one image, D66).*
Proposed by branch fw89-e71-rf.

**Finding:** the stock doesn't detect the chip. Its driver table has one entry per build, and the
key it looks up is a constant; the E71 build links the Bright driver, the EL71 build the
HD155153NP one (doc/hw/gsm-l1-rf-bright6pla.md facts 1–4). The RF SSC is write-only, so no
answer can be read back from the chip either.

**Decision (proposed):**
- At every radio start (`l1hw_rf_board_init`, platform/gsm) FW89 takes the Bright 6PLA when the
  phone's calibration holds the Bright's AFC sub-range blocks as the E71 stock's driver needs
  them: EELITE 307 (version 1, 12 bytes, step ≠ 0) and EEFULL 5436 (version 1, 20 bytes, lowest <
  highest ≤ 63, calibrated and start sub-range in between). Otherwise the HD155153NP (the
  HD155165BP on the S68). Facts 15, 23.
- Why the calibration: it is written per phone at the factory for the chip fitted, the Bright's
  stock stops (a fatal error) without these blocks, and the HD155153NP's stock never uses them.
  A board that moved chips without its calibration moving too has no working stock either.
- The selection and every chip-specific telegram are in hal/rf (`hal_rf_select`); layer 1 asks
  the port for the chip only to time the transmit window (`l1hw_rf_chip`).
- Checked on the 152 dumps on this machine whose stock has the AFC output table: the result is
  the chip each stock build drives, 16 Bright and 136 HD155153NP (fact 4).

**Implementation:** `platform/gsm/rf_detect.c` (pure, host-tested on the fullflashes);
`hal/src/rf/rf_bright.c`; SieGSM's port gains `l1hw_rf_chip()`, `l1hw_rf_end()`,
`l1hw_rf_transmit_end()` and the init telegram's `gap`, its init limit grows to 19.

*Amended the same day (owner): "implement everything on the E71 … the AFC sub-range, as the stock
does it."* The sub-range now follows the stock's output 2 (facts 25–28): the AFC correction takes
the (sub-range − calibrated) × step offset, and the camp's watch moves the sub-range one step
when the AFCVAL's mean settles outside EELITE 307's window. **Where it differs, and why:** the
stock writes the move back to EEFULL 5436 and takes it at the phone's next start; FW89 never
writes EEFULL (AGENTS.md's kept regions), so the move lives in RAM, is taken by the next radio
start (R7 and the offset together, `l1hw_rf_subrange_set()`) and is lost at power-off. Every
radio start logs the chip and why (`telephony: rf …`), and the sub-range has its own lines
(`telephony: l1 subrange …`).

*Amended 2026-12-18 (owner, "Yes implement writing into EEFULL"): an exception to "EEFULL is
never written".* A move is saved into **EEFULL block 5436 at +0x12** as the stock saves it, so the
phone's next start takes it too (and the next radio start, as before). Only that field of that
block: the HAL refuses every other byte of BCORE, EELITE and EEFULL whatever the caller asks.
- The stock's way (doc/hw/eefull-write.md): a new copy of the whole block below the partition's
  last record, programmed in the stock's order (allocated, fields, being written, data, valid,
  then the old copy obsolete), so a cut of power leaves a valid copy at every step; read back and
  checked. The plan comes from the layout found on the fullflashes and the stock's own trace, and
  the stock, booted on a copy carrying FW89's record, appends its next record after it and keeps
  it valid (fact 7).
- FW89 doesn't do the stock's clean-up: with no partition that has room, or two valid copies
  after a cut, it writes nothing and says so (`telephony: l1 subrange save of <n> failed
  <-errno>`); the move still applies at the next radio start.
- How: SieGSM's `l1hw_cal_eefull_write()` from `gsm_l1_work()` (its thread, never the frame
  interrupt), after the watch or `fw89 telephony subrange up|down` (a test hook) moves the
  sub-range; on FW89 `platform/power/eefull_write.c` (the plan, pure, host-tested) and
  `hal_cfi_eeprom_window()` (the HAL's guard opened on the new record and the old copy's state
  word only, under the /data lock, since EEFULL shares a read-while-write partition with /data).
- A reflash keeps the saved value: the kits never write EEFULL (flash89's kept ranges). A
  fullflash read back from such a phone differs from the base fullflash in EEFULL, which
  `fw89img`'s kept-region check reports; build images from the phone's own current fullflash.
- Checked: host `test_eefull_write`, emulator `eefull` (E71: a move saved, nothing else of the
  kept regions changed, the next start takes it).

## D131. Everything outside the core is a package in the apps area

*2026-12-18, fw89-packages (owner decision on D111's plan), not yet on hardware.*

**Decision (owner):** the image keeps the core, and everything else is a package that the
flasher writes into the apps area. The core is:

- boot, kernel, drivers and HAL;
- powerd, the store and installer, and /app;
- telephony, calls, SMS, contacts, alarms and the clock;
- the UI shell (idle, menu, switcher, dialogs);
- Settings, Files, and the crash and log tools (Developer);
- the console with its recovery commands, `install` included.

The phone must stay usable with an empty or erased apps area: it boots, makes calls, and installs
a package file opened in Files or given to `install` in the terminal. The kit's default packages
go into the apps area with the image. The EL71/E71 keep option (a), apps at
0xA1000000–0xA1800000.

**Amended 2026-12-18 (owner):**
- **No packages on the card.** Kits no longer put copies in /card/fw89/packages, and the phone
  no longer installs from there. Opening a moved app that isn't installed says "Not installed";
  the store app (doc/store-plan.md) is to offer it later.
- **Erase drives keeps installed packages** on every board (below).
- **Helix stays in the core.** This revises "Helix moves" below: only Vorbis, Opus and AMR-WB
  move.
- **Relinking stays as it is** (a background job with the "Updating apps" dialog). No fixed
  export table.

**Borderline items (owner, "all as recommended"):**
- JPEG and PNG decoding stay in the core (wallpapers, contact pictures, Java). The Pictures app
  moves.
- Mbed TLS moves with the browser. Nothing in the core needs it: GPRS and OBEX don't, and the
  debug-only test HTTPS server (services/init/src/httpd_tls.c) has stubs in release images. Java
  also uses it (MessageDigest), so it stays in the image until Java moves (below).
- The SSH server (dropbear with libcrypto) stays in the core, in release and debug images.
- The core keeps MIDI, MP3 and AMR-NB for ringtones and alerts. Vorbis, AAC, Opus, AMR-WB and
  Helix move.
- The video engine moves into the player's package together with the FFmpeg calls.
- License texts: the core's About keeps the core's notices, and packages carry their own.

**Done in this step:**
- **Apps as packages.** `FW89_PACKAGED_APPS` (CMake: `default`, `none` or a list) builds Music,
  Browser, Java (the j2me app), Pictures, Video, Viewer and Documents as UI-app packages
  (`OUT/packages/<name>.elf`, built with the SDK by `fw89_app_package`). The default applies to
  every image with an apps area; RAM-boot payloads and the S66 shell keep them built in.
  - The image keeps a stub of each (`ui/appmgr/packaged.c`): id, name, icon and status line, so
    the menu, the switcher and `fw89_app_start` see the app as before.
  - Opening a stub loads `/app/bin/<id>` into its slot (`load_package`). When the app closes,
    the package is unloaded and the stub comes back.
  - Console commands (`fw89 pictures ...`) load the package first.
  - A package that is not installed: a toast says "Not installed". (Until 2026-12-18 a copy in
    the card's `fw89/packages/` was installed first; the owner dropped card copies.)
- **Libraries a package carries.** `fw89_app(... PACKAGE_LIBS targets)` links libraries into the
  app's package, and the image goes without them.
  - Documents carries the archive readers (libarchive with zlib, bzip2 and zstd: 223 KiB). In
    that image, `fw89_archive_*` answer `-ENOSYS` (`sdk/src/archive_none.c`).
  - `fw89pkg.py elf` now takes archive members only when something needs them, as a linker does.
  - Imports are the names that relocations use, so references in sections `--gc-sections`
    dropped no longer need exports.
- **FFmpeg is the "ffmpeg" library package on every image with an apps area**, built by CMake as
  a default package. The EL71 benchmark found it as fast from apps flash as built in (D111,
  owner's ffbench result).
- **The flasher** (`tools/fw89.py flash`) preinstalls the image's default packages
  (`OUT/packages/*.elf`) unless `--no-default-packages` is given. `fw89.py run` and the emulator
  tests get them the same way.

- Packages are built for one image. They see that image's build conditions as their built-in
  copies did: `FW89_DEBUG` in a debug image (test hooks such as Music's held read) and
  `FW89_SGOLD_FULL` (the SGOLD phones' Java/jam folders).
- **Licence texts:** the image's About lists only what the image contains. A component in a
  package (licenses.toml `package`: FFmpeg in ffmpeg; libarchive and zstd in documents) goes
  with it. Such a package is a .pkg89 with `share/LICENSES.txt` (gen_licenses.py --package),
  and About lists it after the image's own once it is installed. Packages of FW89's own code
  only stay plain .elf files: the FW89 entry covers them.
- **The start-time benchmark** is `fw89 app-start-bench [ROUNDS]`. On a phone without a console
  (the S66), it starts from `/card/fw89/app-start-bench.txt`.
  - Round 1 is the cold start. Each app is timed from the request to its first frame and to the
    UI taking keys again.
  - For packages it also times the store open: the record, the data window with .data copied
    and .bss zeroed, and the hot window.
  - After the rounds it times the relink a new image brings: the core id is salted and the store
    mounted again, so the next start relinks once more.
  - The store's mount line now gives its time and the flash part of it (`mounted in N ms (flash
    F ms, E erases, K KiB programmed)`).
  - Emulator, EL71 flash times:
    - Opening a package takes about 0.1 ms: these apps run in place and copy one 4 KiB data
      page.
    - Request to first frame takes 100–120 ms for packages and 120–180 ms for the built-in
      Files, Settings and Apps.
    - The relink of 8 modules (2.7 MiB) takes 13.5 s.
- **The relink after a new image** (measured 2026-12-19, EL71 in the emulator, the default
  packages):
  - It rewrites every record whole at a new place: 2684 KiB programmed, no erases. FFmpeg is
    2 MiB of that.
  - With EL71 write times, 13.5 s in all, of which 11.7 s is in programs. With instant flash it
    is 5.1 s, of which 3.3 s is driver overhead; the linking itself is under 2 s.
  - On the phone, the chip's typical times (2 ms a 1 KiB buffer) give about 6 s of programs, up
    to 4 times that at its maximum times. The CPU part is a CRC pass and a copy of each record,
    and the relocations.
  - A relink can't be skipped per module today: 528 of the 546 exports moved between two builds
    that differed only in store and dialog code, so every module's imports change with any
    image.
  - **The relink is a job.** At the first start of a new image, the store mounts without
    relinking. The UI then runs the relink as a store job, showing "Updating apps 3/8" over the
    home screen with a bar by bytes programmed, and "Apps updated" at the end.
    - The phone stays usable meanwhile: calls work, and Cancel hides the dialog. Opening a
      package says the store is busy.
    - `fw89 app-relink` does the same on demand (the next start relinks once more).
  - The progress dialog now changes its lines in place instead of rebuilding itself ten times a
    second. Rebuilding cost 15 s of a 28 s relink in the emulator; with in-place updates the
    relink takes 13.8 s with the dialog shown.
  - **Options to make the relink rare (not done; for the owner):**
    - Stable export addresses: a fixed-address slot table in the image, one `ldr pc` slot per
      export in an append-only order (all 546 exports are functions). Modules link to slots,
      so an image whose slot table is unchanged, or only grown, relinks nothing. The cost is one
      extra jump per call into the core, and 4.4 KiB. A module comparing an export's address
      with the core's own pointer to that function would see the slot instead.
    - With slots in place, per-module skips: a module whose resolved imports equal its veneers
      is marked current with one word in its record's state area, not rewritten.
    - Relinking only what links: imports through a small per-module table rewritten alone.
      This needs position-independent modules (-fPIC), a bigger change to fw89pkg and the store.
    - Relinking each module at its first open instead of at start. The cost is spread out, but
      the first video after an update waits for FFmpeg's 2 MiB.

**Sizes (image bytes in flash, before → after):**

| image | before | after |
|---|---|---|
| EL71/E71 debug | 8873 KiB | 6940 KiB, 740 KiB inside the 7.5 MiB fw region |
| EL71/E71 release | 8508 KiB | 6584 KiB, 1096 KiB inside it |
| S66 release (code and data) | 4375 KiB | 4060 KiB |

On the S66, FFmpeg was a package already (D114): its saving is the apps and the readers.

After the second step (the VM, the codecs, the video engine and the CJK font, 2026-12-18):

| image | after the first step | after the second |
|---|---|---|
| EL71/E71 debug | 6940 KiB | 5415 KiB (70.5 % of the 7.5 MiB fw region) |
| S66 release (code and data) | 4060 KiB | 2691 KiB |

The packages (EL71 debug): codecs.pkg89 118 KiB, video.pkg89 188 KiB (the engine 282 KiB as an
ELF), j2me.pkg89 656 KiB, cjkfont.elf 338 KiB, documents.pkg89 208 KiB, ffmpeg.pkg89 944 KiB.
Free apps area with all 17 default modules: EL71/E71 10540 of 15872 KiB; S66 972 of 8064 KiB.

**Free apps area with the default packages:**
- EL71/E71: 13176 of 15872 KiB. Now that the image fits, flash map 3 applies in full:
  0x800000–0xF80000 and 0x1000000–0x1800000 are both writable.
- S66: 3444 of 8064 KiB; empty, 6144 KiB free (the piece from 0x1600000 shares its partition and is flasher only).

**Alternatives considered:**
- Leaving the menu to list installed packages only, without stubs. Rejected: the grid's
  keypad positions, the idle softkeys (Music) and the `fw89_app_start` callers (Files opening
  pictures, videos and documents) all name apps by id. Stubs keep every caller unchanged and
  cost about 60 bytes each.
- Building each package from the app's sources with firmware flags (`TARGET_OBJECTS`) instead of
  fw89pkg. Rejected for the apps: building them with the SDK proves they use only the SDK. For
  the libraries the app carries, the image's own archives are used, compiled as ARM code.
- Installing a missing package automatically at boot from the card. Rejected: an install takes
  seconds per MiB on the phone. It happens when the user opens the app, with the progress bar.

**Second step (2026-12-18): the VM, the codecs, the video engine and the CJK font.**
- **A firmware-only export list.** `sdk/exports-firmware.txt` names core functions that FW89's
  own packages may import but third-party ones may not: the VM host's platform calls (Jazelle,
  the CPU governor, the cache, IMEI), audiod's decoder plumbing, the video engine's audiod and
  graphics hooks, and two LVGL font helpers.
  - `fw89pkg.py elf --firmware` links against it and writes `firmware=1` in the manifest. The
    store resolves those names only for such modules (`APPSTORE_FIRMWARE`). Apps built with the
    SDK alone get `-ENOENT` for them as before.
  - The core id hashes both lists, so a firmware-list change relinks like any other.
  - Alternative: exporting these through the SDK. Rejected: they are internal and change with
    the core; the SDK's list is a promise to outside developers.
- **Libraries opened per use, behind shims in the core.** Each moved part keeps a small shim with
  the same functions. The shim opens the library package (`core_library_open`) on first use and
  closes it when the last user is done:
  - **"videoengine"** (in video.pkg89, 282 KiB): `services/video/src/shim.c`. It is opened from
    the first open video to the last. Without it, `video_open` returns `-ENOPKG`.
  - **"codecs"** (codecs.pkg89: Tremor, Opus, AMR-WB): audiod registers proxy backends
    (`services/audiod/decoder/src/dec_library.c`) that open the library per stream. MP3, AAC,
    FLAC, AMR-NB, MIDI and Helix stay in the core for ringtones and alerts.
  - **"javavm"** (in j2me.pkg89: phoneME's VM and ROM image, Mbed TLS for MessageDigest, LodePNG,
    miniz, JPEG): `services/java/src/vm_library.c`. It is opened when a MIDlet starts and closed
    when it ends, so the VM takes no RAM otherwise. After a VM fault (`-EIO`) the library stays
    open, as the VM's state is not trusted to unload.
  - A store write needs every module closed (`open_one`), so an install or relink waits until
    the video, the stream or the MIDlet ends. The job says "busy" meanwhile.
- **Hot code.** The image ran the interpreter, the decoders and the video engine from SDRAM
  (`.sdram_text`). Their packages list the same objects in `<name>.hot` (`obj:` patterns on
  archive members), and the store copies them to the hot window while the library is open.
- **`ld -r --force-group-allocation`** in fw89pkg: C++ COMDAT groups otherwise stayed separate
  sections (phoneME: 1131 sections, more than the store's 48).
- **The CJK font is the "cjkfont" library package** (cjkfont.elf; 336 KiB on the EL71, 186 KiB on
  the S66).
  - The core keeps proxy fonts `ui_font_cjk_<n>` (`tools/fonts/cjk_proxy.py`). Each forwards to
    the package's font while the library is open, otherwise to `ui_font_cjk_<n>_base`, the
    image's own small part (the arrows and other symbols in the CJK ranges). Glyphs neither
    has are LVGL's placeholder box.
  - The store keeps the library open whenever it is not writing (`fw89_store_pin`). Before a
    store write (install, uninstall, relink), it closes it. The UI first finishes its frame
    (`ui_cjk_busy`), then relays out the screen with the boxes. After the write, the store
    opens it again and the UI relays out with the font.
  - The font runs in place from flash: no RAM copy. Text stays readable as boxes, nothing
    crashes or hangs, and the UI answers keys (test/emu/cjk_font_test.py: font, boxes during a
    slow install, boxes without the package, the font back after reinstalling).
  - Alternatives:
    - A RAM copy while the store writes: rejected by the owner (336 KiB).
    - Keeping the font open and refusing writes: an install would then wait for nothing the
      user can see.
- **Licence texts per package.** licenses.toml's `package` may be a list. Tremor goes with
  video and codecs, libopus with video, and phoneME with j2me.

**Erase drives and the apps area (2026-12-18, owner: it must not erase installed packages):**
- **SGOLD2 (EL71/E71, S75, S68).** Erase drives erases the blocks of the data MTD only
  (`fw89_data.c` `reset`). The flash maps keep data and apps disjoint:
  - EL71: data 0xA1800000–0xA3F40000;
  - S75/S68: data 0xA1000000 onwards;
  - apps on every board at 0xA0800000–0xA0F80000, plus 0xA1000000–0xA1800000 on the EL71.
  - test/emu/erase_drives_test.py now flashes the default packages and requires the same
    modules after each erase and restart (EL71: 17 modules kept).
- **SGOLD (S66, S65).** Erase drives erases the FW89 disk's pool (`fw89_sgold_storage.c`).
  - On the layouts with an apps area, the pool never includes the apps runs.
  - One case could reach them: a phone still on the old single disk
    (0xA1000000–0xA1800000 inside it, before the apps area). It is recognised by
    `old_tags`: sectors in that range starting with the disk's tag. An installed package's
    bytes could start a sector with those 8 bytes.
  - `old_tags` now counts them only when the apps area's own first sector carries the tag, which
    the store's records never do. A phone with an apps area is then never taken for an old
    disk, and Erase drives leaves its packages.
  - Nothing remains where Erase drives can't hold. The S66's pooled verify (sgold_format)
    checks that nothing outside the disk changed. The apps range was among its allowed ranges
    before and stays so, as the flasher writes it.

**Unused code in packages (owner, 2026-12-18).** Every package's link (`fw89pkg.py elf`) has
used `ld -r --gc-sections` since D111, rooted in the manifest's entry and the
`.fw89.exports` names. Measured against a final link with the same roots (EL71, FFmpeg), it
keeps exactly as much: 1 363 288 bytes of code from 1 645 488 in the objects. FFmpeg's code is
what its 40 exports reach, nearly all of it through the codec, parser and demuxer lists, which
stay whole (every decoder kept); only `avformat_find_stream_info` reaches 14.8 KB on its own.
The "about 1118 KiB built in" figure compared KiB with bytes and other flags: FFmpeg was ARM
code built in too. The one input that GC could not cut was phoneME, whose merged C++ sources
were built without function sections. They now are (`tools/java/build_phoneme.py`). javavm:
code 754 368 → 695 192 bytes, read-only data 243 771 → 232 883, relocations 36 935 → 33 560,
record 1 765 376 → 1 626 112, j2me.pkg89 671 834 → 618 243. Every other package is unchanged.
The java test passes on it. Constructors stay refused (fw89pkg.py), so nothing reached only
through `.init_array` exists to keep. A relocation costs 20 bytes in a record: FFmpeg's 20 952
are 409 KiB of its 2032 KiB, a possible later saving (done in D133: 11 KiB, a 1636 KiB
record).

**Not moved yet, and why:**
- **Mbed TLS for the browser and the SDK's `fw89_tls_*` (257 KiB in the core).** The browser and
  the debug HTTPS server use it through the SDK's TLS API (19 functions in `sdk/src/tls.c`).
  Moving it needs a "tls" library behind a shim, like the video engine. It is left for the
  store work (doc/store-plan.md), which needs TLS itself. Java already carries its own copy.
- **Languages.** There are no extra ones to move: the UI has English and Russian (assets/strings),
  both kept. CJK text in names, messages and files is the font's.
- **Demos.** uidemo and hello are debug-only test fixtures that most emulator suites drive.
  Release images have neither.
- **cellmon** is the telephony diagnostic and stays with telephony.

## D132. The stock EEPROM through the sieeeprom library

*Task fw89-sieeeprom, 2026-12-19 (owner: "Let's create a dedicate sieeeprom MIT library for
reading/writing EEPROM and EEFULL so that we don't have to solve these issues within FW89").*
FW89's EELITE and EEFULL reading and its one EEFULL write go through **sieeeprom**
(`third_party/sieeeprom`, MIT, its own repository next to FW89's like sieffs and siesexit). The
library reads and writes both layouts (NSG: EL71, E71, S68; SG: S75, S65/S66) the stock's way.
It also implements the stock's mount check, its repairs after a power cut, and its clean-up
(reclaim). Its `doc/format.md` documents each rule with a source; doc/hw/eefull-write.md facts
11–13 are the new hardware facts.

- `platform/power/eelite.h` keeps its API (`eelite_find`, `eelite_flat`, `eefull_read`).
  `eelite.c` is now a wrapper with no libc, no .data and no .bss. It and the library's reader
  (`sieeeprom.c`) stay in the image's first erase block for the bootcore's service hook.
- `platform/power/eefull_write.c` is now FW89's write policy over the library. The plan/apply
  code it had moved into sieeeprom.
- `tools/eeprom.py` calls the library's host tool, as do `tools/re/stock_bootsvc.py` and
  `stock_battery.py`. FW89 no longer has a second copy of the format.

**What changes, all toward the stock:**
- Blocks with data units and an inline tail now read correctly. On the E71 these are 3309,
  16385 and 2334 bytes; the old reader read them as one run, the bug eefull-write.md listed.
- With two valid copies, the reader takes the copy the stock's mount keeps (the first found).
  The old reader took the later one.
- State words are read as the stock rounds them. 0xFF80 is now obsolete; the old reader's
  0xAAAAAAAA mask read it as valid.
- A new copy goes to the fullest partition with room, as the stock does (sieffs B1). The old
  writer preferred the old copy's partition.
- The write refuses, and writes nothing, when the stock's mount would change something first,
  or when a byte the record needs isn't erased.
- An EELITE version of 0x80 or more reports the stock's size (5 bytes less). No dump has one.

**What stays:**
- D124: EEPROM reads at run time.
- The only write is EEFULL 5436 +0x12 (D130 amended).
- The HAL's EEPROM window opens on the new record and the old copy's state word only.
- The /data lock is held around the write.

**The stock's clean-up: off for now, to be supported later** (owner, 2026-12-19: "Off for now, but
support it in the future"). When neither EEFULL partition has room, the stock copies the fuller
partition's valid blocks over and erases it (eefull-write.md fact 11), and sieeeprom does the same
byte for byte. Running it from FW89 would widen D130's exception from programs to an erase of a
256 KiB EEFULL block, and would also cover the repairs after a cut. For now FW89 never calls
`sieeeprom_reclaim` or `sieeeprom_repair`: a save that needs room fails with `-ENOSPC` until the
stock reclaims at its next boot. FW89 is to support the clean-up later; turning it on will be its
own amendment of this decision.

**IMEI cipher.** The cipher (EELITE 76 / EEFULL 5009) stays in FW89 (`tools/imei_cipher.py`,
`platform/imei`). The tables and keys are Siemens data that FW89 bundles at build time. Its
decryption isn't part of the EEPROM format, and moving it would not fix anything.

## D133. The store keeps relocations as streams (amends D111 "Reading /app", D115, D131)

*2026-12-19, fw89-reloc-compact (owner: "yes do it", on D131's measured 409 KiB of FFmpeg's
relocations), not yet on hardware. Proposed; the coordinator numbers it at merge.*

**Decision:** a record keeps only the relocations that a move or a relink can change, as
streams of sites, with the addend left in the relocated word (REL style). The record format is
`FW89APP3`. A `FW89APP2` record (D115: a 20-byte `struct srel` per relocation) that has
relocations shows as stale, and its relink or a move writes it in the new format. One without
relocations is current as it is.

**What a record keeps** (`lib/appstore/src/relocs.h`):
- every word that refers to an import;
- pointers (ABS32, TARGET1) to the module's own regions;
- PC-relative words (REL32, PC24, CALL, JUMP24, THM_CALL) from one region to another, or to an
  absolute address. Code moves with its record while hot code and variables stay at their
  window addresses, so the distance between regions changes.
- Not kept: PC-relative words inside a region (a region moves whole), pointers to absolute
  addresses (they never change), R_ARM_NONE and R_ARM_V4BX. In FFmpeg that drops 10 913 of its
  20 952 relocations, in the Java VM 7465 of 33 560.

**The byte layout.** Positions run over the regions as if laid end to end: code (veneers
included) from 0, hot code from up4(code size), data from that plus up4(hot size). Data sites
lie in the stored data image. Every number is ULEB128.

```
block   := stream*                       keys strictly increasing
stream  := key, count, len, then len bytes of items holding count sites
key     := 2 k + 1                       the sites that use import k (any region)
         | 2 (8 src + 2 tgt + pcrel)     sites in region src (0 code, 1 hot, 2 data) aimed at
                                         region tgt (3: an absolute address), PC-relative or not
item    := q << 2 | t                    a site 4 q bytes after the previous one (the first:
                                         after 0); t: 0 ABS32, 1 CALL, 2 JUMP24
         | q << 2 | 3, byte e [, bitmap] e & 3: added to the position; (e >> 2) & 7: the type
                                         (ABS32, CALL, JUMP24, TARGET1, REL32, PC24, THM_CALL);
                                         0x20: the .elf had a BLX there; 0x40: zero; 0x80: a
                                         bitmap follows, bit i: another site of the same type
                                         4 (i + 1) bytes on (at most 32 bits). The last site
                                         is the next item's previous one.
```

There is one stream per import and one per (source region, target region, PC-relative) for
the module's own words, so the branches between two regions have a stream per pair. The header
(still at +1024, same size) gives the block's offset and length in bytes. It also gives two
counts the reader checks the block against: `nrel[3]`, the relocations each region's section
gets in the .elf, and `ncross`, the PC-relative own sites, which become local symbols there.

**Bitmaps where smaller, measured.** The own pointers, in bytes:

| module | gaps only | RELR bitmaps | the mix chosen |
|---|---|---|---|
| ffmpeg | 8113 | 8380 | 5570 |
| javavm | 25942 | 19488 | 12939 |
| documents | 1605 | 1748 | 984 |
| browser | 297 | 196 | 144 |

Gaps alone lose on pointer tables, and RELR's 32-bit bitmap words lose on scattered pointers.
The encoder makes a run of same-type sites one bitmap item where that takes fewer bytes than the
single items it replaces.

**Moves and relinks** don't run the link again. They change each kept word in a copy of the
record, which is then written as before: power-cut safety, the commit word and the lock are
unchanged (the host tests cut power at every write of a relink, a move and a conversion).
- **Own sites.** The word gains the move of its target region; a PC-relative one also loses
  the move of its own region.
- **Imports.** The addend is read back from the word, using its place, the import's old address
  (in the old veneer) and the old veneer. The word could have been linked direct or through the
  veneer: the reading with the smaller addend is tried first. A reading counts only if
  `elfload_apply` makes the same word from it. The word is then linked for the new place and
  address with `elfload_apply`: through the veneer when out of reach, BLX for Thumb.
- **Conversion.** A `FW89APP2` record is converted in the same pass: its list becomes streams,
  the metadata before it is copied, and code, hot code and data move to their new offsets. The
  copy is smaller.

**Reading /app (amends D111).** A module is still a relocatable .elf that installs anywhere and
links as the original. It is now made from the streams:
- **Sections.** One per region, and its relocations in stream order.
- **Symbols.** The null symbol, then the three regions' sections, then one local symbol per
  PC-relative site between regions, at its target. The site's word holds the usual addend
  (−8 ARM, −4 Thumb, 0 REL32). Then the exports, the entry and the imports. D111's "one local
  symbol per relocation" is gone.
- **Bytes as the compiler wrote them:** every byte that no relocation touches, and every
  import's word (with its addend; a BLX stays a BLX).
- **What changed (test_appstore.py `same_module`'s expectations):**
  - A branch inside a region has no relocation and stays linked: its distance doesn't depend
    on the place.
  - A pointer into the module is relocated against its region's section, and the word holds
    the target's offset in the region, not the compiler's addend to its own symbol: the record
    has no per-site addend to give back.
  - A pointer to an absolute address holds that address.
- `same_module` checks every site of the original by these rules, then links both files at two
  placements and requires the same bytes. The file read again after installing it, or after a
  relink, a move or a conversion of its record, is byte for byte the same.
- A read resumes the streams where the last one stopped: `struct appstore` keeps each
  stream's place, so a copy in 512-byte or 16 KiB pieces doesn't decode from the start each
  time.

**Measured** (EL71 debug and S66 release, the default packages; emulator times are the
phone's console times, latest upstream emulator, EL71 flash times):

| module (EL71) | relocation bytes before | after | record before (KiB) | after (KiB) |
|---|---|---|---|---|
| browser | 13 880 | 946 | 40 | 28 |
| cjkfont | 160 | 17 | 344 | 344 |
| codecs | 21 360 | 662 | 176 | 156 |
| documents | 110 140 | 3 534 | 456 | 352 |
| ffmpeg | 419 040 | 11 156 | 2032 | 1636 |
| j2me | 13 760 | 1 154 | 36 | 24 |
| javavm | 671 200 | 17 662 | 1588 | 948 |
| music | 14 480 | 1 110 | 40 | 28 |
| pictures | 12 280 | 1 041 | 40 | 28 |
| video | 9 700 | 670 | 32 | 24 |
| videoengine | 37 640 | 1 743 | 280 | 244 |
| viewer | 4 420 | 337 | 20 | 16 |
| all 12 | 1 328 060 | 40 032 | 5084 | 3828 |

| | before | after |
|---|---|---|
| EL71 apps area used / free (of 15872 KiB) | 5196 / 10676 KiB | 3940 / 11932 KiB |
| S66 apps area used / free (of 8064 KiB) | 5032 / 3032 KiB | 3780 / 4284 KiB |
| EL71 mount at start | 490 ms | 370 ms |
| install ffmpeg.pkg89 (steps) | 10.05 s, 2028 KiB programmed | 8.93 s, 1632 KiB |
| install browser.elf (steps) | 0.57 s, 39 KiB | 0.53 s, 27 KiB |
| relink of the 17 records after a new core | 18.67 s (15.21 s flash), 5061 KiB | 14.87 s (11.66 s flash), 3805 KiB |

App starts are unchanged within 1 ms for every app and every round (opening a package stays
about 0.1 ms), except the Java list: j2me's load and create went from 83 to 114 ms in all four
runs of the new image. Its record holds the same linked bytes as an independent link, and moving
it to the front of the area, or `struct appstore` back to its old size, changes nothing; its
start doesn't reach the store. The cause is not found.

The relink was timed by the first boot of an apps area linked against a shifted core
(`fw89.py flash --package-shift 0x40`). The start benchmark's own relink measurement and
`fw89 app-relink` answer -EBUSY on the EL71 debug image both before and after, because the CJK
font library stays open.

**Not chosen:**
- Each site's addend kept in the record, so that pointers would come back as the compiler wrote
  them: 4 bytes a pointer, 28 KiB more for FFmpeg's 7293 (its streams are 11 KiB in all) and
  93 KiB for the Java VM's 23 811.
- RELR alone: larger on everything measured (above).
- Import sites in the per-region streams: the relink resolves one import at a time, and a stream
  per import names it once.

## D134. A format skips a block only when its erase is known to have completed; tests start with /data formatted

*Task fw89-test-speed, 2026-12-19: the emulator now takes a NOR erase's real time (about 1 s for
256 KiB), so every test that booted an erased data region spent over two minutes (EL71, 157
blocks) or over five (S75, 381 blocks of 128 KiB) formatting /data before `fw89_main` started,
and timed out. The owner: "Let's update the test so that they don't have to format /data and do
the skipping blocks during format".* Proposed by branch fw89-test-speed.

**Decision (proposed):**
- **A block that reads all FF is formatted without an erase only when its erase is known to have
  completed:** the chip's blank check passes it (Intel/ST command set 0x0200: 0xBC, 0xD0, SR5;
  the EL71's, E71's and S68's M58PR512LE), or FW89 erased it to completion itself just before in
  the same power-on (sieffs `trustblank`, D96's Erase drives). Every other block is erased first,
  as the stock's format does. sieffs takes the chip's check as an optional `blank` callback of
  its flash (`erased_to_completion()`); FW89 gives it through `hal_cfi_blank_check`,
  `flashmap_blank_check` and the data MTD's `SIEFFS_MTDIOC_BLANKCHECK`.
- It applies wherever FW89 formats or erases /data: the first start on an erased region, Erase
  drives (a block that passes the check is neither erased nor counted in `erased=`), the format
  of a drive a cut left (D125), and the mount's repair of erased blocks. The S66's Erase drives
  erases every sector of its disk (no blank check on its chip; it no longer skips sectors that
  only read blank) and formats them with `trustblank`: each sector is erased once.
- **Emulator tests start with an empty /data,** the volume FW89's format writes, made on the host
  by mksieffs once per layout and geometry (`tools/fw89.py empty_data_image`,
  `build/data-empty/`, in check.sh's `emu_prepare`); `fw89.py flash` and `run` carry it by
  default and `--blank-data` leaves the region erased. The tests of the format, a first boot,
  Erase drives, cut formats, the stock FFS and the installer keep their erased or stock flash.

*Why:* an erase cut late by power can leave cells that read as ones but are not erased; the
datasheet asks for the block to be erased again ("As data integrity cannot be guaranteed when
the block erase operation is aborted, the block must be erased again") and gives the blank check
to tell ("checks whether a main array block has been completely erased"; M58PR datasheet Rev 2,
sections 4.6 and 4.17; Intel's P30: "especially useful in the case of erase operation interrupted
by a power loss event"). A read alone can't tell such a block from an erased one, and a region
found erased at a start may be one a cut left. The check takes 3.2 ms against about 1 s for an
erase. Chips without the check (the S75's Intel pair and Spansion dies, the S66's 880D) have no
safe way to skip, so they erase as before. The empty volume of the tests is what the format
writes: in the emulator the EL71's data region after FW89's format (with or without the blank
check) and mksieffs's image are the same bytes but for the root's time stamp, and FW89 mounts
it with "0 repaired" and no format (doc/hw/nor-flash.md fact 38, "Skipping erased blocks").

*What follows:* in the emulator an EL71 first start on an erased region formats in 2.4 s instead
of 130 s, and a test's boot reaches `fw89_main: ui` in about 5 s on the EL71 and S75 instead of
134 s and 325 s. The S75's first start on an erased region still takes about 320 s; only the
tests that check it wait that long.

## D135. EL71 and E71 use one CIF buffer for preview and stills

FW89 uses the stock single-frame preparation and trigger for both preview and photos.
This bounds DMA ownership to one 320 × 240 planar frame. A worker converts it to BGR
and saves a BMP on request. The app follows D131 and is built in for RAM boot.
The hardware layer polls completion, keeps SDRAM available during capture and blocks
reopening after a failed drain. The stock continuous ring, EEPROM tuning, flash and
recording are outside this first implementation.

Sensor defaults come from the owner's model-specific v45 image. The extractor verifies
probe order and the startup scripts before including them. The S75 and S66 use separate
display bridges and cannot use the direct CIF driver. See [camera hardware](hw/camera-stock.md).

## D-next. Flash map 5: no stock or crashlog region, one apps run per phone (amends D101, D111, D114, D124)

*2026-12-19, owner: "Do it. Forget migration, we'll just reflash everything." Not yet on hardware.*

- **The map (`map_version = 5`, NewSGold boards):** the stock region (A0F80000, 256 KiB) and the
  crashlog region (A0FC0000, 256 KiB) are gone; `apps_low` takes them and ends at A1000000.
  - **EL71, E71:** apps_low A0800000–A0FFFFFF (partition 1) and apps A1000000–A17FFFFF
    (partition 2): one apps run A0800000–A17FFFFF. D114's map 4 switch still applies: once the
    release image fits the fw region, A1000000–A17FFFFF goes to /data and the apps area is
    A0800000–A0FFFFFF, as on the S75 and S68.
  - **S75, S68:** apps_low A0800000–A0FFFFFF; /data from A1000000 as in map 4.
  - **Pieces (D114's map 4 rule, unchanged):** a partition is flasher only when it holds code
    (fw, or the image's tail) or EELITE. EL71/E71: partitions 1 and 2 writable while the image
    fits fw; with the image's tail in partition 1 (`image_into_apps`, today's release image),
    only A1000000–A17FFFFF. S75: partitions 4–7 writable with a release image; a debug image
    whose tail reaches into partition 4 makes it flasher only. S68: partition 1 writable while
    the image fits fw.
- **Removed with them:** the `stock` and `crashlog` region kinds (boardgen, fw89img; region ids
  0x11 and 0x12 are not reused), `CONFIG_FW89_CRASHLOG_*`, the CFI guard's stock-region refusal,
  `fw89_apps_flash.c`'s stock and crash-log exceptions, fw89img's stock-region blobs
  (`build-flash` writes nothing outside the image, the apps area and /data) and
  `--stock-midi-bank`, the apps files' "unread" regions. The image carries everything of the
  stock it uses (D12, D124); D101's crash writer is in EXIT.
- **Image header version 2:** the word at 0x60 (the stock region's address in version 1) is
  reserved, 0xFFFFFFFF; the header lists the fw and apps regions only (3 entries on the
  EL71/E71, 2 on the S75/S68). Every reader (fw89img, `tools/stock_resources.py`, the SGOLD
  `package.py` and `full.py`, `tools/ramboot/mkram.py`) writes or expects version 2 and refuses
  version 1.
- **No migration.** A phone on map 4 or earlier is reflashed with the core and the apps file
  together. FW89 never reads what an old map left in A0F80000–A0FFFFFF: the store treats any
  page there that isn't its own as foreign data and erases it before use (`lib/appstore`
  `space_init`), and nothing else reads it. /data is not moved.
- **Kit:** one apps file per phone (`..._Apps1_From_<addr>.bin`, to the end of the apps area),
  and a new single file, `FW89-<rev>_<PHONES>_Full_From_0008.bin`: the core at 0x80000, erased
  padding, then the apps file, ending where the apps area ends. Not for the S66. D114's reason to
  keep the apps files off the crash log (the stock firmware's copy) is gone: FW89's phones are
  reflashed whole.
- **Amends:** D101's map note (the crashlog region is removed, not kept for the map hashes);
  D111 and D114 (the apps area is one run; the kit's files); D124 (the install tools no longer
  write a stock region; `--stock-midi-bank` is gone).
