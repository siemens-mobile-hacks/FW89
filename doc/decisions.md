# Decisions

Each entry says what holds now, why, and what follows from it. New decisions are added at the
end with the next number; a decision that replaces an earlier one says so. An entry that no
longer holds keeps its number and heading with a short "Superseded by" or "Removed" line naming
its successor, so references don't dangle and numbers are never reused. Amendments are folded
into the entry's text; a "History" line stays only where the reason for a change still matters.
The first entries were made by the owner on 2026-12-06, after the research in
[research/](research/).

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

The S68 has been the third board since 2026-12-10 (D69).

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

The DSP is started with the stock startup stream (mask ROM 0801: EL71 0xA0C83C18, S75
0xA0CBF584; [hw/dsp-boot.md](hw/dsp-boot.md)), bundled into every image and never read from the
phone's flash at run time (owner, 2026-12-14). FW89's own DSP code is added with WRITE_PROG
after the stream's BRANCH (S0.3: the start code zeroes the free P-RAM, so PLOAD records placed
before the BRANCH are lost; see D23).

*Why:* the stream sets up the command routes that the audio path depends on. The owner chose to
keep it rather than write a replacement.

- **Every image carries the stream:** flash images and RAM-boot payloads alike. `tools/fw89.py
  build` takes it from the fullflash the build is given (`FW89_AUDIO_<PHONE>`, else
  `FW89_FULLFLASH_<PHONE>`), checks its SHA-256 against the board's `[dsp] stream_sha256`, and
  builds it into the image (`tools/dsp_bundle.py`, the generated `gen/fw89_dsp_stream.h`, in
  `build/` only, never committed). A shared image carries one per phone.
- **At run time** `platform/dsp` boots the DSP from that copy, after the record walk, hash and
  mask checks (a safety check: a damaged image is refused, not booted). The flash image's stock
  region keeps its stream entry for the install tools, but the DSP boot doesn't read it.
- **Build rules:** a fullflash without an accepted stream fails the build with the reason, and so
  does an fw89 image or RAM payload without a fullflash for each of its phones (D124); only the
  bare bring-up builds warn. A phone whose image carries no stream keeps the DSP off (`dsp:
  refused: the image carries no DSP stream …`).
- *Why bundled:* on the owner's EL71 a RAM boot was refused ("no accepted DSP stream in the stock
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
- J2ME comes after that, using phoneME's CLDC HotSpot VM, ported through its javacall layer onto
  FW89's APIs, with FW89's own MIDP 2.0 (D61). It is the same VM family as the stock firmware's
  "Sun CLDC HotSpot VM".
- phoneME is GPLv2-only, which conflicts with Apache NuttX in one binary (D6). Settled in
  [D61](#d61-j2me-phonemes-cldc-vm-with-fw89s-own-midp-20-is-in-every-image-which-is-therefore-gpl-20-as-a-whole)
  (2026-12-09): every image has the VM and ships as GPL-2.0 as a whole.

*Why:* the owner's priorities after the media player.

*Consequence for v1:* the SDK offers a canvas surface LCDUI can draw on, key press/release/repeat
events with game actions, tones (MIDI later), and file and record storage.

## D17. No stock Siemens ELFs (ElfPack, swilib)

*Owner, 2026-12-06:* "Forget stock Siemens elfs." FW89 will not run existing Siemens ELFs, and v1
keeps nothing for it:
- no foreign-SWI hook; the SVC handler is NuttX's own;
- no drive-letter paths (`0:\`, `4:\`); paths are POSIX only;
- the ELF loader (T7.3) is for FW89's own loadable apps built against the SDK (D16).

## D18. CI: local first, no synthetic boot stub

- `scripts/check.sh` runs lint, the board builds, host tests and emulator tests. It is written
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

*Owner, 2026-12-06, reviewing the first mockups (T0.3), with the owner's amendments of 2026-12-10
and 2026-12-11:*
- **Running apps:** apps keep running when you leave them. A key shows the list of running apps
  and their screens to switch between: the S75's BROWSER (OPERATOR) key at [1,6]. The EL71 has
  the same key at [1,6], labelled DIRECT LINE, with the same stock key code (0x11; T3.3,
  `doc/hw/keypad.md`), so it is the switcher there too. Roles follow the stock key codes, so each
  role is the same key on both phones: MUSIC is [2,6], and play/pause is the side key that sends
  the S75's play/pause code (the bsp's EL71 "PTT"). *Amended by the owner, 2026-12-19:* "On EL71
  swap Play Pause and push to talk key functions." On the EL71 the front key labelled
  play/pause, [2,6] (the bsp's MUSIC, schematic MUSIC), now plays and pauses, and the side
  push-to-talk key [2,10] (the bsp's PLAY_PAUSE, formerly PTT) is the music key; the S75, E71
  and S68 are unchanged (`boards/el71.toml`; doc/hw/keypad.md fact 19).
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

**END and the switcher, like XTask** (owner, 2026-12-11: "When pressing end button on idle
screen, change it to the menu with options "Switch Off", "Restart", "Turn GSM off/on"", "holding
end should not open it. Holding END on idle turns off the screen", and "Red button should
minimize all windows and show Idle screen. When pressing the task switcher key, the current task
should be active. I want to match Xtask"; the coordinator compared XTask, XTask3 and XTask4 in
doc/ui/README.md, "XTask"):
- **END short, outside the idle screen:** the idle screen from any app or screen, every running
  app left on the screen it was on (nothing closed or backed out); the main menu and the dialler
  (its number dropped) close. An open dialog, options sheet or progress is cancelled first (a
  copy stops). In a call the short END rejects or hangs up; with the keypad locked it is
  unchanged.
- **END short on the idle screen** (unlocked) opens the END menu, an options sheet titled
  "Phone": *Switch off* (the shutdown screen at once: the menu is the question, there is no
  other), *Restart*, and *Turn GSM off* or *Turn GSM on* as GSM is. Back or END closes it.
- **END held, outside the idle screen:** back one screen (XTask's held red key is the firmware's
  own red press). In a call it goes to the idle screen behind the call and does not hang up
  (owner, 2026-12-11: "No" to a held END hanging up).
- **END held on the idle screen** turns the screen off, as powerd's backlight timeout does
  (`POWERD_REQ_SCREEN_OFF`); any key lights it again (the first one only lights it, as after the
  timeout). The keypad lock is untouched: held on a locked idle screen it also turns the screen
  off and the lock stays. Nothing switches the phone off from a held END.
- **In the switcher:** a short END does nothing, a held one closes the switcher.
- **Cursor and order:** most recent first; the switcher opens on the second card, the one used
  before the one in front (XTask's Alt-Tab). The switcher key pressed again switches to the
  focused card, as Centre, instead of stepping to the next one.
- **Idle card:** the idle screen (with the main menu and the dialler) is a card, "Idle screen",
  in recency order, its thumbnail the idle screen; it can't be closed. With no app running the
  switcher still shows "No apps running". The left softkey is *Idle* (to the idle screen, the
  apps keep running), as XTask and XTask3 have both.
- **Close key:** `#` closes the focused app (XTask's key); the hint reads "# to stop".
- SDK 0.24: an app's key function sees END only when it is held (as an END press: "back").
- **GSM off** is kept over restarts, like flight mode (services/telephony's settings namespace
  "telephony"), and no call can be made while it is off, emergency calls included.
- ***Restart*** restarts the phone through the stock's SCU reset (doc/hw/watchdog.md facts
  24-26): a flashed FW89 starts again. A RAM boot returns to flash, where the stock firmware may
  load FW89 from a card if patched. FW89 first puts the phone the way the stock's own restart
  leaves it (watchdog.md facts 27-31: PM_WADOG low with its last edge 450 ms old, caches and MMU
  off, the flash asynchronous, every clock on the oscillator), sends the DSP no command, drains
  the console and logs `power: restart: SCU reset as the stock's (...)` first (since 2026-12-11,
  when the owner's EL71 didn't come back). On the EL71 it first blocks backlight activation,
  drains the shared VBOOST through any lit backlight and verifies that the PMIC reports LED2 off;
  a failure takes the normal switch-off path instead, so as not to reset the flash LED control
  pins with an unconfirmed supply ([hardware report](hw/watchdog.md#el71-restart-report-2026-12-13)).
  EL71 and S68 RAM builds request normal stock mode 0x12 in SRAM after the MMU is off (with END
  released, a cleared record let the stock choose switch-off; the paired
  [stock controls](hw/watchdog.md#paired-stock-restart-controls-fact-34) show sustained watchdog
  service with the request); the EL71 writes both revision slots and the S68 writes 0x80000. S75
  and flash builds don't. Physical restart on these phones remains unverified.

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

*How (coordinator):*
- Card presence is decided by **probing the card** (power it, then CMD0/CMD8/ACMD41) at boot and
  whenever `MMC_CD` changes in **either** direction; the stock firmware never reads the detect
  pin either. A card that answers is mounted; one that doesn't is unmounted.
- The detect pin's polarity stays in the board overlay and is used only for logging and for the
  hardware check in T7.4; mounting doesn't depend on it.
- This is right on the real phones (the EL71's detect only works while the card is powered).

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
  is the same physical key on both phones (D20), except the EL71's play/pause and music keys,
  swapped at the owner's request (D20, 2026-12-19).
- **Slider:** reported as the raw levels of its two switches until it's known which level means
  open (T7.4 checks on hardware).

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
- **`rename()` never replaces a name that is taken** (owner, 2026-12-11: "rename onto a taken
  name now returns EEXIST. FW89's file manager already handles that as 'pick another name'").
  sieffs refuses a taken name (`EEXIST`, or `EISDIR` / `ENOTDIR`), as the phones' firmware does,
  and NuttX patch 0007 (`0007-rename-no-replace.patch`) leaves the target to the file system
  instead of NuttX's VFS removing it first, on `/data` and `/card` alike. Callers that mean
  "replace" remove the target first: `lib/safefile`'s commit unlinks `<name>`, then renames the
  `.tmp`. The VFS's removal had replaced files Files' listing did not show, and lost a file
  renamed to another case of its own name (`a.txt` to `A.txt`); patch 0007 also lets FAT rename a
  file to a new case of its own name. Tests: `test/host/sieffs` (the driver's rename rules),
  `test/host/lib/test_safefile.c` (cut.c refuses a taken name), `test/emu/files.walk` (Files
  keeps the editor open with "name taken", and `fw89 fs mv` on both drives).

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
  (RLC/MAC, LLC, GMM, SM, SNDCP: AGPL-3.0-or-later) on libosmocore, in `services/telephony`
  (the port in SieGSM since D90). Telephony is in every image (D66), so the firmware is
  AGPL-3.0 as a whole (NuttX's Apache-2.0 and FW89's MIT code are compatible). This extends D6,
  which allowed GPL only with the owner's OK. GPLv2-only code is still never linked (phoneME is
  D61's exception).
- **Layer 1 is FW89's own MIT code** (SieGSM's since D90), written from hardware facts (stock
  traces, the bsp's `unit/dsp/hle/gsm-l1` reference), with an L1CTL-style interface to the upper
  stack. It runs from ordinary IRQs as in the stock (no FIQ needed for idle; S8.2,
  `doc/spikes/S8.2-gsm-l1.md`).
- **Not in v1's scope** (D10): telephony is not part of v1's acceptance.
- **Order:** register (G1), then GPRS data (G2, testable on the emulator's built-in cell), then
  SMS (G3), then voice calls (G4), then real-network features (G5) and hardware (G6).
- **Radio on real phones:** only by the owner, after emulator acceptance, in a shielded or
  licensed setup first. The IMEI is never changed.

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
- **Card types:** SD and SDHC; MMC, RS-MMC and MMCmobile since D44 (the S75's slot is an
  RS-MMC socket).

## D33. Osmocom upper stack: go, and how it is built (S8.3)

*Coordinator, 2026-12-06, from [S8.3](spikes/S8.3-osmocom.md); implements D30:*
- **Go:** layer23 (`mobile`, `modem`), libosmo-gprs and libosmocore build for the ARM926 NuttX
  target and, on the host, register (with authentication) and attach to GPRS against Osmocom's
  network over `virtphy`. Nothing GPL-2.0-only is linked (`crc16.c`, `isdnhdlc.c`, `hashtable.h`,
  `jhash.h` stay out); libosmocore's milenage/kdf code is taken under BSD.
- **Build:** in every image (D66). Sources fetched at pinned commits by
  `tools/telephony/fetch_osmocom.py` into `build/osmocom-src/`, FW89's own CMake and MIT port
  layer (in SieGSM's `third_party/osmocom/` since D90), local patches as files applied to
  copies at build time (as D28).
- **Layer-1 interface:** layer23's L1CTL protocol over an in-process transport (ring buffer plus
  eventfd). `platform/gsm-l1` stays MIT with its own API; `services/telephony` translates. Layer 1
  must send `L1CTL_GPRS_UL_BLOCK_CNF` for every uplink GPRS block.
- **Threading:** all of Osmocom in one thread (thread-local storage is compiled away on that
  basis), in its own task with a panic hook that logs and restarts it: layer23 calls
  `exit()`/`abort()` on config errors and in 355 assertions, which must not take the phone
  down.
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
  *Owner, 2026-12-19 ("Rework services that sleep now"):* the check runs every 2.2 s with a 5 s
  lease (the stock's period); a client waiting for events calls `watchdog_idle()` and is not
  checked meanwhile ([power-wakeups.md](power-wakeups.md)).
  *Owner, 2026-12-19 ("Cover 1 and 2"):* an idle client is still caught when it hangs in its
  wait: input left waiting 10 s with no beat ("event not handled"), or a liveness ping every
  3 min (`WATCHDOG_PING_MS`) to an idle client unanswered within the 5 s lease ("no answer to
  ping"). Both from the 2.2 s check through the client's `watchdog_source()`; no other wake-up
  ([hw/watchdog.md](hw/watchdog.md), "Idle clients").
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
- **Charging:** FW89 charges as each phone's stock does (D98; the stock runs a charging state
  machine, `doc/hw/charging.md` facts 28–51). It detects chargers as the stock (IRQ_STATUS_1
  bit 0 charger, IRQ_STATUS_2 bit 4 USB supply) and clears CHARGE_CONTROL bit 3 on a supply
  short or unexpected charging, but never sets bit 3; `hal/pmic` refuses CHARGE_CONTROL writes
  except the charge current's own path. PMIC overtemperature switches FW89 off, as the stock
  treats it as fatal. Charge-only start mode is powerd's (T4.3).
  *History:* the first rule (owner, 2026-12-06), "monitor only, never set a charge current",
  rested on T3.5b's reading that the stock has no charging algorithm, which D98 corrected on
  2026-12-14.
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
- **What FW89 announces** until the emulator's EGPRS gap is fixed: GPRS only (no EGPRS), A5/1
  (`third_party/osmocom/patches/gmm-ms-capabilities.patch` replaces libosmo-gprs's test vector
  with GPRS multislot class 1, GEA/0 only, no DTM, 8PSK, HSCSD or UMTS, decoded by
  `test/host/osmocom/test_ms_capability.py`; class 1 because the layer 1 receives and sends on
  one timeslot); on the circuit-switched side A5/1 only (`patches/mobile-no-a5-2.patch`: the
  mobile app offered A5/2 in Classmark 2, which 3GPP TS 43.020 forbids; A5/3 stays off, layer
  1's A5/3 key layout is not verified; `test/emu/telephony.py --both` decodes the classmarks on
  the air); test
  calls use FR or EFR. The stock phones' capabilities are in `doc/hw/radio-capabilities.md`
  (multislot class 10, GEA/1–3, EL71 A5/1 only).
- **Nothing from `bts/` is copied** (it has no licence file): `gsmnet.py` renders its templates
  into `build/gsmnet/` and runs its tools unmodified from the emulator checkout.

## D37. Built-in sample music

Superseded by D105's "Empty music library on new installations" (2026-12-16). It was: flash
images preloaded `/data/music/samples/` with one generated sample per supported format.

## D38. Hardware testing: RAM boot and flashing

*Owner, 2026-12-06: "Let's also come up with the safest hardware check, I don't want to break my
phones."* Coordinator's plan, in `doc/tasks/T7.4-hardware-checklist.md` and T7.5. Since the
per-phone Flasher kits ([D93](#d93-per-phone-flasher-kits-and-built-in-audio),
[D95](#d95-flash-images-answer-the-bootcores-service-hook)) a phone may run an installed image;
the first plan's rules that every check runs from RAM before any flash write and that one phone
stays on stock are gone. What holds:
- **RAM boot.** The phone's boot ROM loads programs over the serial cable; the bsp's
  `boot.sh` and preloader (validated on hardware) set up SDRAM, load a payload and run it. FW89
  has a RAM-boot build (T7.5) that runs entirely from SDRAM and writes the phone's flash only in
  the stock FFS volumes (below).
- **Flashing: never a full fullflash,** never touching BCORE, EELITE or EEFULL. Installs go
  through the per-phone Flasher kits for the owner's web-tools flasher (D93), which preserve the
  bootcore, EEPROM and user volumes. Backups are reads with the same tool.
- **What RAM boot still touches:** the PMIC and peripherals. FW89's RAM-boot build writes only
  PMIC registers and values the stock firmware writes (audited list in T7.4; per PMIC
  identification, below), starts at the lowest backlight and volume levels, never touches
  charging, and runs with the charger unplugged.
- **Risk rule (owner, 2026-12-06: "if anything is risky I would rather not do it"):** every
  hardware step is labelled with its worst case. A step whose worst case is worse than "take the
  battery out and the phone is exactly as before" — charging, a PMIC write or level the stock
  doesn't use, a speaker or backlight level above the stock's — is listed as optional with its
  risk, and happens only if the owner asks for it after reading that. The FFS writes, the card
  writes and the radio's transmitting below are the owner's own exceptions.
- **Cable:** the EL71 kit's PL2303 at 1,625,000 baud, the S75's FT232R up to 921600 (D42, D47);
  the tested speeds and load times are in [ramboot.md](ramboot.md).
- No build variant (D66): a read-only RAM boot, if the owner wants one again, would be a runtime
  switch (the mount option `ro` exists in the sieffs glue), not a second image.

**The memory card** (owner, 2026-12-10, after the S75 RAM boot printed `storaged: mounted /card
read-only`: "card was read-only, that was not intended"): RAM-boot images read and write the
memory card as a flash image does.

**The FFS volumes, read-write** (owner, 2026-12-11: "let's switch the RAM boots to support writes,
I'm confident enough in sieffs now"). RAM-boot images mount the phone's own FFS volumes, `/data`
(FFS_0), `/cache` (FFS_1) and `/config` (FFS_2), **read-write on the phone's flash**, with sieffs
(D67). Taking the battery out doesn't return the FFS's contents to what they were: a file FW89
wrote stays, and the stock firmware sees it at its next start. The kit says so and asks for a
fullflash backup before the first write-enabled RAM boot ([ramboot.md](ramboot.md), "Writing the
FFS"). What may be written, and how that is enforced:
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
- **`tools/ramboot/check_flash_writes.py`** fails the build unless `hal_cfi_put` calls
  `hal_cfi_writable` before its one halfword store and can panic, `hal_cfi_writable` reads
  `fw89_board_stock_ffs`, no FW89 source but the NOR driver and the boot's EBU set-up names an EBU
  window register, and the ID probe and the OTP read are as below; the flash-boot EBU set-up,
  read configuration register writes, `up_progmem`, MTD flash writers, the crash log's writer and
  stock code stay denied.
- **Read-while-write:** a volume that shares a flash partition with what FW89 reads of the
  phone's flash while it runs (EELITE's calibration) is mounted read-only (`data: FFS_<n> shares
  a flash partition with <region>: read-only`); on the three boards none does. Reads of the
  volumes go through the MTD's lock, as programs and erases.
- **Still forbidden:** any write outside those blocks (BCORE, EELITE, EEFULL, the firmware, the
  apps and crash log regions), lock-down, protection and configuration register writes, burst
  mode; the stock-only PMIC allow-list and charging rules are unchanged.

**The flash dies' identification** (owner, 2026-12-10, after the S68 RAM boot couldn't see /data
and /cache, asked whether to allow a read-only ID probe: "Yes"). RAM-boot images read the flash
dies' identification once at boot. The commands, each a 16-bit write to the die's window
([hw/nor-flash.md](hw/nor-flash.md) facts 22–26):
- **0x98, CFI Query,** at word 0x555 (byte offset 0xAAA), then reads of the query words;
- **0x90, Read Identifier,** at the die's base, then reads of the manufacturer and device words,
  only for the Intel/ST command sets 0x0001, 0x0003 and 0x0200 (as the stock firmware);
- **0xFF, Read Array,** at the die's base, after each of the two;
- on an AMD die (command set 0x0002) the stock's autoselect: 0xAA at word 0x555, 0x55 at word
  0x2AA, 0x90 at word 0x555, the manufacturer and device words 0x01 and 0x0E, then Reset (0xF0).
  `flash id:` prints `0001:227e:2230 cfi 0002 32 MiB`.

They come from one routine, `hal_boot_flash_id` (`hal/src/boot/flash_id.S`), run from SRAM with
IRQ and FIQ masked, from `hal_boot_ebu_ram()` before anything reads the flash (before the FFS
mounts): CS0's die through CS4 at 0xA0000000 and CS2's through CS6 at
0x90000000, as the stock probes them, each window's write protection lifted only around the call.
Never program, erase, (un)lock, lock-down, clear or read status, suspend, or write a configuration
or protection register. `check_flash_writes.py` accepts this one routine by name and command set
(every store in it a `strh` of 0x98, 0x90 or 0xFF set by the instruction before, and 0xAA and
0x55 only as AA, 55, 90 in a row, unconditional and without a branch) and fails on any other
command or unprovable store there.

**The AMD command set** (the owner's S75 has the Spansion S29WS256N, CFI command set 0x0002,
[hw/nor-flash.md](hw/nor-flash.md) facts 27–36), with the same limits as above:
- **Programs and erases** use the stock's sequences on the S75 (fact 33): the write-buffer program
  (unlock, 0x25 and the word count at the program address, at most 32 words, the data, 0x29 at the
  sector), the word program (unlock, 0xA0, the word), the sector erase (unlock, 0x80, unlock, 0x30
  at the sector), every unlock cycle at the sector's own address + 0xAAA and + 0x554. The driver
  waits on the DQ6 toggle, fails on DQ5 with Reset (0xF0), and on a write-buffer abort (DQ1) with
  the abort reset (0xAA, 0x55, 0xF0); it reads the data back after a program and checks an erased
  sector is blank. No suspend: the S75's volumes share no bank with what FW89 reads (fact 31).
- **S75 stock mounts (2026-12-16).** The owner's installed a6dabccb reported 228, 16 and 46
  protected sectors respectively. Before mounting each eligible stock volume, FW89 checks each
  physical sector. On S75 0001:227E:2230 it may clear a volatile DYB only on a protected sector
  wholly within a single stock volume. [Stock sequence and evidence](hw/s75-flash-boot.md). Any
  remaining protection or failed check keeps the volume read-only. Shared banks and globally
  read-only mounts skip clearing. Pooled storage and ordinary program/erase paths never request
  it. PPBs, the PPB lock, lock register, password and Secured Silicon remain untouched.
- **The S75's apps area (owner, 2026-12-23: "yes, but only for the duration of the installation.
  then turn it back on if possible").** The owner's S75 comes up with these sectors protected too,
  so no package could be installed, removed or relinked. For each block the store programs or
  erases, `fw89_apps_flash.c` clears that sector's DYB if it is protected, writes, and sets the
  DYB again in the same call; the sector is read back both times. `hal_cfi_apps_dyb()` takes only
  the one block `hal_cfi_apps_open()` has open, on S75 0001:227E:2230, in flash images. A sector
  that a PPB keeps protected stays unwritten.
  Installed S75 startup sets volatile read timing separately (D84).
- **Every AMD cycle goes through `hal_cfi_put()`,** which asks `cfi_amd_allowed()` for each cycle
  on an AMD die's window and stops the phone on anything that isn't part of the ID, program, erase,
  reset or single-sector DYB sequences above, and on any program data, write-buffer word
  or confirm, or sector erase outside `hal_cfi_writable()`. `check_flash_writes.py` checks that
  `hal_cfi_put` calls it before its store, that it calls `hal_cfi_writable`, and that no
  `cfi_amd_*` function stores a halfword itself. `test/host/flashmap` runs the driver against a
  model of the chip.

**The S66 RAM image** (owner, 2026-12-13: "switch the main fw89 to rw") writes the three stock FFS
volumes as the installed S66 image does, mounted at `/data`, `/cache` and `/config`. The owner
holds two matching 32 MiB reads of this handset. Its guards:
- The NOR driver checks every store against `hal_cfi_s66_ffs()`, which covers only A0260000–A0800000
  and A1800000–A2000000. In a RAM boot `hal_cfi_sgold_disk()` stores nothing (the audit's
  `--s66-ram` mode checks this), so the installed image's pool sectors stay out of reach.
  Those sectors hold the running stock firmware.
- The MMU maps everything outside those two ranges read-only, so a stray store faults.
- Erase drives (`fw89_storage_reset()`) returns `-EPERM`, and a pooled FW89 drive found at
  start mounts nothing.
- `test/emu/sgold_storage.py --ram` writes, restarts, reads back and removes a file on each
  volume. It requires the bytes outside the FFS ranges to be unchanged.
Physical program and erase timing, protection and power loss on this chip remain untested on
hardware.

**The hardware kit's serial upload** (2026-12-12). Keep the BSP preloader for SDRAM setup
and load a second stage in SRAM for full RAM builds. Reuse flasher89 framing with RAM-only
commands, 64 KiB blocks and XXH32 readback. No flasher89 flash commands are linked. The
stock preloader remains available with `RAM89=0`. See [ramboot.md](ramboot.md#hardware-kit-serial-upload).

**The radio** (owner, 2026-12-10: "let's also build EL71 with GSM on"; 2026-12-18: "And default
to TX on"). RAM-boot images start the radio as a flash image does: layer 1 and the Osmocom stack
on every board (one image per screen size and build type, D66, D84, so no GSM variant). Every
image transmits by default, RAM boot included: it registers, takes calls and SMS and attaches
GPRS as a flash image does, so the risk rule's "battery out, and the network's records are as
before" doesn't hold for it. FW89 builds no image with
`SIEGSM_RECEIVE_ONLY` (the switch stays in siegsm, unused). Radio on real phones still follows
D30 (a shielded or licensed setup first, the IMEI never changed).
- **The rails:** the radio's are written with the stock's four values only, the same on the EL71,
  S75 and S68 (RF_VOLTAGE 0x12 and 0x1A, RF_ENABLE 0x01 and 0x03, traced on a network start,
  [hw/pmic-stock-writes.md](hw/pmic-stock-writes.md) S-RF); the SIM's supply is on the list too
  (SUPPLY_ENABLE_1 0x0D).
- **The transmit switch is the bench's** (owner, 2026-12-21: "Remove the option to turn off GSM
  transmit"; it was in Developer → GSM transmit from SDK 0.48 on): debug builds keep `fw89 radio tx
  on|off` on the console, the key `receive_only` of the settings namespace `telephony` on the
  phone's `/data`, off by default, read at the next start. Release builds don't read it, and an
  "off" kept by the old switch (the key `transmit`) is ignored by every build, so no phone stays
  silent with no way back. `fw89_telephony_transmit_get` still says what this session does;
  `fw89_telephony_transmit_set` answers -ENOTSUP. `fw89 radio off|on` stops and restarts layer 1
  without a rebuild, and the END menu has GSM off. `test/emu/transmit_test.py` (EL71 off and on
  across restarts; the S68's real refusal, no fault injected) covers it.
- **Refused, at the command and again at every start**, when the phone's own IMEI was read
  neither from the flash OTP nor from the EEPROM (the test IMEI is never sent from a phone), or
  when its transmit calibration fails `gsm_l1_transmit_check()`: EELITE 1-3 (APC DAC tables,
  0x334 bytes), 5 (PCL map, 0x100/0x200/0x400), 6 (ramp profiles, 32 bytes each), 7 (channel
  corrections, 0x3CC/0x798/0xF30), 15 (0x0C), all version 'K', and 27 (AM loop, version 1,
  0x1C), with every profile block 5 names for GSM 900, DCS and PCS inside block 6
  ([hw/gsm-l1-calibration.md](hw/gsm-l1-calibration.md) facts 18-23). The console says which:
  `telephony: transmit refused (<why>, block <id>, <-errno>)`. A session that doesn't transmit
  camps without registering, without location updating or a PDP context.
- **The transmit power (G6, the owner's "start the calibrated power ramp"):** every burst's ramp
  is the stock's, from the phone's own EELITE blocks at run time
  ([hw/gsm-l1-calibration.md](hw/gsm-l1-calibration.md) facts 27–38): the ordered level clamped to
  the band's limits by the stock's table, the profile by level, set (slider, RF_ANT_DET),
  temperature and battery state, the channel's correction of the top, written to the TPU's ramp
  RAM at each transmitting frame's start as the stock's slot 0; R6 sub-registers 4–7 carry the AM
  loop's block 27 pairs ([hw/gsm-l1-rf.md](hw/gsm-l1-rf.md) facts 25–26); R3 stays the stock's
  constant 0x3F81. The access burst takes MS_TXPWR_MAX_CCH; an order on a channel applies from the
  next reporting period in 2 dB steps (45.008; the stock's own rule not found).
  `test/emu/tx_power_test.py` finds FW89's init telegrams, burst telegrams, their times and the
  ramp RAM equal to the stock's on the EL71 and S75 (DCS 512, GSM 900 30). Not done: multislot
  ramps (one timeslot's ramp only) and power control steps in the emulator
  ([emu-gaps/2026-12-11-no-power-control-orders.md](emu-gaps/2026-12-11-no-power-control-orders.md)).
  The S68 stays refused (no block 27; its HD155165BP's power control unknown).
- **The board temperature (2026-12-11).** Asked "Should FW89 read the temperature sensor so transmit
  power follows the stock exactly?", the owner answered "yes". FW89 reads the stock's AMC channel 3
  (the NTC beside the VCXO, +M_0 −M_9 with the 120 µA source, stock-traced ADC_CTRL values only)
  every 30 s under the ADC's lock, converts it with the phone's EELITE 67 type 3 entry and the
  stock's NTC table, and runs the stock's monitor with block 15's thresholds for the ramp's
  temperature state ([hw/battery.md](hw/battery.md) facts 28–36; [hw/gsm-l1-calibration.md](hw/gsm-l1-calibration.md)
  fact 28). The table is stock data, bundled into every image at build time (`ntc-table`, found
  by shape and SHA-256, never committed; D124). Without the entry, the table or acceptable
  thresholds the state stays 0 and `fw89 telephony report` says why. No SDK change: `fw89
  power-info` and the report print it. `tx_power_test.py` compares the ramps at the emulator's
  board temperature input (about 22 °C, state 1) and checks FW89 alone at about 22 °C (state 1)
  and 63 °C (state 2).
- **The AFC start value from the VCXO temperature (2026-12-11).** Asked to "compute the AFC start
  from the VCXO temperature" the stock's way instead of the fixed AFCVAL 0x4800, the owner answered
  "yes". At layer 1's start and for every cell search FW89 reads the temperature (the board
  temperature above: the stock's VCXO channel reads the same sensor), evaluates the phone's
  oscillator model from EEFULL 5439 and maps it through EELITE 306 (or EEFULL 5437's fixed value)
  to AFCVAL, written with ENAFC as the stock writes it, on all three phones
  ([hw/gsm-l1-rf.md](hw/gsm-l1-rf.md) facts 27–34). EEFULL is read only here (`eefull_read`); the
  stock's learning writes 5439's accumulators and resets a bad 5437, FW89 writes neither. Missing
  or refused blocks, a falling curve or no temperature keep 0x4800, and `fw89 telephony report`
  says why (`telephony: l1 afc …`). No AFC tracking after the FCCH and no learning yet (amended
  2026-12-19, D130: a refused FCCH's frequency moves the AFC for the rest of its search; then
  D137: the stock's AFC loop in the search and the idle camp). No SDK
  change.
- **Tests follow what the start says** (`test/emu/uidemo.py` `transmits()`: `telephony: transmit
  on`, or `off` / `refused (...)`; owner, 2026-12-11: "yes"). A boot that transmits gets the full
  registration checks; one that may not (the S68: `telephony: transmit refused (calibration,
  block 27, -2)`) gets the receive-only state: the cell found and camped on (`telephony:
  unregistered <operator> signal <n>`; the status bar shows the cell's name with every bar dim,
  as for no service, doc/ui/README.md "Status bar"), the system information and the SIM read, the
  refusal printed once, no uplink burst on the air and no registration (`test/emu/telephony.py`,
  `ramboot_test.py`); the screenshots wait for the cell camped on instead of the registration
  (`uidemo.wait_registered`). No board name is in the tests: once the S68's transmit facts exist
  and its start says `transmit on`, its tests take the full registration checks again.

**The IMEI** (owner, 2026-12-11: "Read the actual IMEI from OTP"; 2026-12-18: "Also add a fallback
IMEI detection from EEPROM if current detection comes out empty"). Every image, RAM boot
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
  Any other command set: nothing is sent.
- **Never written:** no OTP or protection register program, no lock, no PPB/DYB, no Secured
  Silicon program. `check_flash_writes.py` checks the routine as it checks the ID probe (only
  those commands, every store a `strh` after the `mov` of its command, the AMD unlocks only as
  AA, 55, 88 or AA, 55, 90, 00), and the RAM-boot emulator test allows CS0 exactly one more CFI
  Query or one Secured Silicon entry. `hal_cfi_put()`'s guard is unchanged: the NOR driver still
  refuses the Secured Silicon commands.
- **The EEPROM fallback:** when the OTP gives no IMEI (blank, not read, not BCD, a wrong check
  digit), every image takes the stock's own encrypted copy: EELITE 76, else EEFULL 5009
  ([hw/imei.md](hw/imei.md) facts 15–20), read only. The cipher is stock data: its two nibble
  tables and 8 keys are found in the board's fullflash at build time by the code pattern around
  them (`tools/imei_cipher.py`, generated into `fw89_imei_cipher.h` as D124 bundles stock data),
  checked against one hash and by decrypting that fullflash's own 76 and 5009 into valid IMEIs;
  nothing of them is committed. A build without the fullflash has no cipher, and the EEPROM says
  "no cipher". It is accepted only when valid (both checksum bytes, 14 decimal digits, byte 7 the
  Luhn digit) and used as the OTP's would be: it unlocks transmit, it goes to the stack, About
  shows it with its source ("… (eeprom 76)"), and the boot banner and `telephony: imei <digits>
  (eeprom 76)` say where it came from.
- **No valid IMEI** from either gives "IMEI unknown" (About says "Unknown", the console says why)
  and the network stack keeps its old test IMEI 358900000000890, which is never sent (transmit is
  refused).

**Every PMIC revision** (owner, 2026-12-12: "The PMIC (Dialog) can be absolutely any revision; the
stock firmware works with every revision of the power chip, all quirks are visible in the
firmware; better to repeat it 1:1."). FW89 handles every PMIC identification as the stock does, on
every board ([hw/pmic.md](hw/pmic.md) facts 16, 24–36):
- **Every identification is accepted.** FW89 derives the stock's type from it (`hal_pmic_type_of()`:
  0x84, 0x04, 0x85, 0x05, 0x86 → 0–4, on the EL71 also 0x06 → 5, anything else the unknown type
  0xF) and runs on with any of them, as the stock does; the start log names the type.
- **The values that depend on the type come from one table** in the PMIC's owner
  (`hal/src/pmic/pmic_type.c`), used by every PMIC user (light, radio rails, SIM supply, audio,
  switch-off, SUPPLY_CONTROL_1 at start) and by the RAM-boot allow-list. On the S75 and the S68
  nothing the stock writes depends on the type. On the EL71 LIGHT_CONTROL, RF_VOLTAGE,
  SUPPLY_ENABLE_1, SUPPLY_CONTROL_1 at start and SWITCH_MUX_5's mask do (types 0/1, 2/3, 4/5 and
  unknown).
- **The RAM-boot allow-list is per identification** (`hal_pmic_allowed(id, reg, value)`): the
  traced values where every type gets the same, and for the type-dependent registers the type's
  own values from the stock's code with addresses, since no trace can show another type. Writes
  are refused if the identification couldn't be read.
- Not copied for any type: the parts of the stock's start-up image for registers FW89 doesn't
  otherwise write (pmic.md fact 5; `fw89 sim pmic-stock` writes three of the S75's and S68's, the
  same for every type); VLPREG and the PMIC's SLI, which FW89 doesn't use (facts 31, 34).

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

Superseded by D43/D111 (2026-12-17) and D131 (2026-12-18). It was: everything FW89 ships stays
built in, because loading apps from `/data` or the card with NuttX's ELF loader cost 0.4–5 s per
open for a player-sized app ([S9.1](spikes/S9.1-app-load-speed.md)).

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
- **The design** D111 builds on (D111 replaced this entry's "not in v1" on 2026-12-17): direct
  calls in ARM code, imports through the D16 table, a blank-check format of the area, and
  `platform/sd` bouncing DMA for non-identity buffers. The prototype stays on branch
  `fw89-xipapps`.
- **The area** was reserved on 2026-12-06 (owner: 8 MiB on both phones, "Let's make that
  partition 8Mb on S75 too"), so installing apps needs no move of users' `/data`; its current
  layout is D114's apps areas (flash map 3). The owner wants users to be able to change its size
  some day, but **resizing is not designed now** ("let's not get more into resizing for now").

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
  unrecognised load still counts as discharge. *Amended by
  [D141](#d141-the-battery-level-follows-the-battery-the-stocks-average-and-measurement-rested-readings-correct-the-offsets-amends-d45)
  (2026-12-19): the drop at the learning's end, steps learned as load, rested readings correct the
  offsets, the stock's average and measurement instead of the 2-minute smoothing and 1 point a
  minute.*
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
- Defaults: brightness 5 (D26), backlight 30 s, automatic keypad lock off (never; owner,
  2026-12-10). When it is set it locks only on the idle screen; in an app or under a dialog the
  timeout passes without locking.
- A DSP command wakes the DSP, and power-down is refused while it's in use.
- Debug-only fakes of the voltage and charger stand in for what the emulator can't model
  (`doc/emu-gaps/2026-12-06-pmic-d1094xx.md`, `doc/emu-gaps/2026-12-14-charging-supervision.md`);
  `ui-status batt=` stays a test override.
- Open: no backlight fade (stock: one step per 27.7 ms), no keypad-light control, the loaded
  curve and battery-type detection unused, idle CPU load unmeasured.

## D46. S75 W2182: boost gate, write allow-list, RAM-boot probes (T3.2c)

*Coordinator, 2026-12-07, from T3.2c's report (`doc/hw/w2182.md` facts 1–17):*
- On the S75 the backlight boost may start only after `hal_w2182_gpio_safe()` returned 0 (GPIO3,
  the flash LED's enable, read back as an output driven low), in RAM and flash builds. Otherwise the
  display stays off and the W2182 is powered down.
- RAM boot writes only W2182 register values traced from the stock, like the PMIC allow-list
  (the eight GPIO-block values).
- Single-purpose RAM-boot HAL-test payloads (`os/bare/build.sh --ram <board> haltest <suite>`) are
  the format for hardware probes; only suites on build.sh's `ram_suites` list may be built so.
- **The gate** (T3.2c part 2, 2026-12-07, `doc/hw/w2182.md` facts 18–25), in RAM and flash
  builds: `hal_dif_init()` runs `hal_w2182_hold_flash_off()` first; the boost values
  (LIGHT_CONTROL 0x3E, LIGHT_ENABLE 0x05) are accepted only while the hold-off is confirmed.
  Without it, RAM boot has no display (`ui -19`) and flash builds draw through the DIF with the
  backlight refused (`hal_light_display()` writes only the PWM level and returns -EPERM). GPIO 87
  stays low while the flash LED is held off, as in the stock. The probe reads exactly the stock's
  38 set-up reads.
- Open, needing an owner decision or a W2182 emulator model: the W2182 clock trim (register 0x88
  against counts in 0x94/0xA0) can't be derived statically; before FW89 writes registers
  0x408–0x418 it must read GPIO3's pin function back again.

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
- Open: the EL71 slider lock (its polarity is unknown, D27), the headset button (no SDK role
  yet).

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

*Coordinator, 2026-12-07, from T5.1d's report, with the amendments of 2026-12-11 to 2026-12-18:*
- `dsp/flac` decodes FLAC (up to 16 bits) on the TeakLite, bit-exact with dr_flac on every
  fixture; audiod registers `flac-dsp` above dr_flac and falls back to it (`audio.dsp_decoders`).
  EL71 and E71 only: the S75 and S68 keep dr_flac (the frame window and predictor history need
  XRAM whose availability during modem activity is unverified there).
- Budget: with GSM layer 1 on the same DSP (D66), FLAC uses D:0A00–2A5F (frames streamed through
  a window at D:1C00–2A5F) and shared RAM 0x380–0x55F, its commands 53/54 go on pipe 1 (one owner
  per pipe), and it refuses frames while a traffic channel claims its XRAM (`dsp_xram_claim()`);
  dr_flac decodes those. The packet channel writes FLAC's shared staging words, so layer 1 claims
  them (`dsp_staging_claim()`) from before it writes them until the DSP has taken them, and FLAC
  leaves those frames to dr_flac. [audiod-decoders.md](audiod-decoders.md) and
  [hw/dsp-memory-map.md](hw/dsp-memory-map.md) facts 26 and 28 have the details.
- A DSP command blocks the stock PCM interrupt (dsp-boot fact 16): slices are **64 samples**.
  Back-to-back 128-sample commands at a track's start made the stock player replay half of its
  1 ms output ring (23 replays in 24 plays; 0 in 96 with 64; 2026-12-12, accepted by the owner).
  FLAC sends up to eight 64-sample commands per decoder thread wakeup, chained by the completion
  interrupt only while the input window and shared PCM buffer have room: this keeps the headset
  timing limit on each command and roughly halves
  [elapsed decode time](audiod-decoders.md#flac-on-the-dsp-t51d). The DSP path takes about 40 % more time
  than 128-sample slices did; 32 kHz stereo still decodes about 8x faster than real time ([audiod-decoders.md](audiod-decoders.md),
  [hw/dsp-boot.md](hw/dsp-boot.md) fact 16). Measured in the emulator only; hardware timing is
  pending.
- dspasm refuses r6/r7 as address registers; decoded PCM returns to the ARM.
- **Video soundtracks:** the default uses the [DSP interpolation filter](video-audio-dsp.md) where
  the output rate is two to six times the input. MP3 and AAC-LC run as DSP jobs in files and
  feeds alike (D108, D122); the debug key `audio.dsp_decoders = 2` adds flac-dsp for FLAC video
  soundtracks. The earlier partial DSP transforms for MP3 (the window) and AAC (commands 56 and
  58) are gone (*owner, 2026-12-17*, the review's arch 5).

## D56. Parallel check.sh (T0.5)

*Coordinator, 2026-12-07, from T0.5's report:*
- check.sh runs the emulator tests as parallel jobs, longest first (`build/check-times.txt`);
  `CHECK_JOBS` sets the limit, default half the cores (owner, 2026-12-10, for faster iterations).
  `CHECK_JOBS=1` runs one at a time. Shared inputs are built once in a preparation step; while
  jobs run (`FW89_CHECK_PARALLEL=1`) the build and flash tools refuse to write shared outputs.
  `CHECK_TESTS` and `CHECK_BOARDS` run a subset of the emulator tests and boards.
- Adding a test is one `emu_test [--alone] NAME BOARDS PATTERN SCRIPT ARGS` line (BRIEF.md,
  AGENTS.md). A test that compares with the host clock (`nuttx-nsh`'s uptime check) runs alone.
- Values in parallel match the serial run except load-independent noise and PM_WADOG's longest
  interval (one tick later under load, inside its window; measured with 48 tests).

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
  and moving it into `services/` for one user would be the larger change. HTTPS is D59's; pages
  are plain text with numbered links.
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

- **Uplink LLC frames of at most 251 bytes** (the built-in cell took no longer ones): the SNDCP's
  N201-U is capped at 240 when a PDP context's TUN comes up (SieGSM's
  `third_party/osmocom/port/inproc/l23_pdp.c`), so that longer packets are segmented. Live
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
- **Layer 1 reports the channel** to layer23 as L1CTL names it (chan_nr 0x08 | tn) and moves the
  FACCH and SACCH blocks; the speech frames stay in the DSP (the handset's audio path is D91).
  A5/1 ciphering, FR, EFR and TCH/H are in [gsm.md](gsm.md#calls-and-ciphering); AMR is
  disabled. The emulator's microphone supplies silence
  ([emu-gaps](emu-gaps/2026-12-06-microphone-input-silent.md)), so speech itself is unverified.
- **What is not the stock's is said so:** the stock rewrites a fill frame into the FACCH buffer
  every four frames and FW89 does not (the network decodes FW89's FACCH); the status words' bit 1
  is taken as the CRC flag by inference.
- **The test is the Osmocom network**, SieGSM's `test/emu/gsmnet_call.py`, alone in check.sh: the built-in
  cell takes no calls. A local MNCC endpoint answers 1001 after assignment. The test waits for
  CONNECT ACK and active call state before hanging up. Two-handset tests cover speech.

*Why:* layer 1 follows the stock where the stock is traced; a call's radio channel is the part
every later feature (speech, handover, ciphering) stands on.

## D64. One image with GSM service and GPRS: the mobile app with the modem app's GPRS stack in it

*Owner, 2026-12-10, on being shown the two separate images (mobile: the number, calls; modem:
GPRS): "Both".*

- **The telephony app ("both", every image's, D66)** is OsmocomBB's `mobile` app (MM, CC: the registration with the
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
- **Still missing** (2026-12-10; the current state is in [gsm.md](gsm.md)): the routing area
  update after a cell reselection, and a transfer cut by a dedicated channel.
- **Owner, 2026-12-13:** release the Osmocom VTY tables after reading the configuration. FW89 has no live VTY. Future live commands or a configuration reload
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
  user can change"*): Settings > Processor offers 208 MHz (the default, as above), 104 MHz and
  "52 MHz (best effort)" (owner's name for it), kept as `cpu_max_mhz` in the UI's "system"
  namespace (`FW89_SYS_CPU_MAX_MHZ`, SDK 0.19, 0.21) and applied when the UI starts; `fw89 cpu
  max [208|104|52]` sets it until the next start. The idle switch returns to the capped state.
- **104 MHz the stock's way** (owner's plan, 2026-12-11): `hal_clock_run()` makes the stock EL71's
  switch from 208 to 104 MHz, step for step: the AHB on the PLL, the EBU on the AHB at 104 MHz,
  PHASE2 powered down (clocks.md fact 23). The end state is the stock S75's and S68's running
  state (CGU_CON1 0x00220002, CGU_OSC 0x00030101; CON2 differs only in CLK48M, which USB needs;
  clocks.md fact 22). 52 MHz is the EL71's own 52 MHz state, the CPU divider / 2 on that 104 MHz
  AHB (fact 25). Going back to 208 MHz is the stock's switch up (fact 24). fSYS, FPI1, AHB_PER,
  FPI2 and CON3 never change, so baud rates, the MMC and SIM clocks, the STM and the tick keep
  their rates. Verified in the emulator on all three boards (clocks.md "The running clock's
  cap"): the CGU registers equal the stock S75's, the HAL clock suite, 8 boots at once at each
  cap with no SIM reset, `telephony.py --both` at 104.
- **The radio lifts a 52 MHz cap** (owner, 2026-12-11: "yes lift the cap for radio/data too"): a
  dedicated or packet channel lifts it to 104 for as long as it is open (`CPU_CLIENT_RADIO`, held
  by layer 1 as `CPU_CLIENT_SIM` is by the SIM driver); the scan and the camp stay at the cap. At
  52 MHz GPRS after a call fails in the emulator on all three boards (GPRS before the call works,
  twice as slow), not investigated further; it was first taken for a gap of a clock change during a
  call ([not an emulator gap](emu-gaps/README.md#not-emulator-gaps)),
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
- No image preloads music; the player uses what is already on the phone or card (D105, "Empty
  music library on new installations").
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
  the one-boot GSM and GPRS pass (check.sh's `telephony` row).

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
  shows with the SDK's `fw89_inflate` (miniz's, already in the image).
- **One copy of the theme wallpaper:** the dark one is stored, and the light one is tinted from it
  at run time by an affine colour map that `tools/ui/gen_images.py` fits by least squares. Its
  pixels differ from the old light copy by at most 1 level of red, 4 of green and 2 of blue in
  RGB565 (mean 0.23 levels, mostly the dither); the faint rings are a little fainter. The
  tinted copy takes 150 KB of heap (EL71) while the light theme is shown.
- **One copy of the snowflake, in every image** (flash and RAM boot; owner, 2026-12-11, "Yes,
  store one copy of the snowflake"). A tint can't serve the boot image: its snowflake sits on a
  radial glow that is dark in one theme and flat white in the other (the best affine fit is off
  by up to 55 levels in 99 % of the pixels), so the glow is drawn at run time instead.
  `tools/ui/gen_images.py`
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
- **Cost:** the picture is made when the boot or shutdown screen is shown (again only if the
  theme changes meanwhile): EL71 about 20 ms to inflate and 40 ms to draw, S75 and S68 10 and
  20 ms, in the emulator clocked at 8 ns per ARM instruction (`--qemu-icount shift=3`, 10 ms
  clock steps; the console's `ui: boot image …` line gives the phone's own). The glow takes
  little of it: in RGB565 it changes at about a hundred radii, so one quadrant is filled from
  that list without square roots and mirrored; the square root and the mix are only for the
  snowflake's soft edge. Heap: the picture, 124,320 bytes (EL71) or 38,016 (S75, S68), while
  the screen is up, freed when it goes; while drawing, also the inflated snowflake (139,968 or
  43,200 bytes), the buffer behind `fw89_inflate` (up to 1.5 times that) and the radii
  list (20 KB or 11 KB).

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
- `sieffs_statvfs` and the host tool's `info` estimate usable file data after the driver's
  reclaim and write reserves and each piece's storage costs (sieffs `ce23537`, 2026-12-13).
  NuttX rounds down to 1 KiB blocks for `df` and FW89's OBEX service. Metadata, fragmentation
  and record or index limits can reduce what a particular write fits. `sieffs_obex_space` and
  the host tool's `obex-info` retain the stock calculation for comparisons.
- Verified in the emulator: `test/emu/nor_data.py` passes on both boards (a
  preloaded volume mounted without formatting, files kept over restarts, `fw89 rww` without a
  lost tick, 8 power cuts each with every file old or new, `fw89img verify`). The driver's host
  simulator models the program regions, and the stock firmware's own trace replays under the
  same rules. Not verified on real hardware.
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
- *2026-12-19, the owner (option 1 of the S68 `ramboot` finding), sieffs `f2a0264`:* **a full
  `/data` can always delete.** sieffs deletes by writing the directory's record anew (256
  bytes, so that a cut never leaves a listed file that can't be read), where the stock clears
  the entry in place and needs no room (`sieffs/doc/stock-ffs.md` D3). On the S68 a refused
  upload was listed by its close and then couldn't be removed (`ENOSPC`): the volume's free
  bytes were in gaps too small for that record, the one empty block is kept for reclaims, and
  the reclaim had nothing dead to free. Now every other write leaves, once written, a gap for
  that record outside the kept empty block, or is refused; `unlink` and `rmdir` take that gap.
  In the S68's `ramboot` test the push's close is now refused for that reason, and the upload
  is not listed and frees what it wrote (as on the EL71 and S75 before).
  Writes are refused a little earlier, only on a fragmented full volume, by less than the room
  of the refused record and a directory record (2,688 bytes on the EL71 and S68 for a 2 KiB
  piece, 2,368 on the S75). The format on the flash stays the stock's. A volume a driver before
  this change filled that far stays undeletable until something else frees a gap
  (`sieffs/doc/differences.md`, "A full volume can always delete").

## D68. /data is sieffs only; MIDP on /rom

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
  `-data.img`).
- **RAM boot (D38) mounts the phone's own partitions:** `/data` is the stock `FFS_0`, `/cache`
  `FFS_1` and `/config` `FFS_2`, read where the stock firmware keeps them, with each volume's
  `ids=` from the phone's drive table (D67), read-write on the phone's flash (D38). A partition
  that is not there mounts empty and read only.
- **The EL71's stock `FFS_0` gets 256 index slots a block:** it holds 11,042 records of the
  stock firmware (EL71v45) and stores files in 1 KiB records, so with data.defconfig's 128 its
  index was full after 1.2 MB of new files; 256 a block is 32,768 slots, 256 KiB of RAM. The
  sieffs glue's `records=` option counts slots per erase block.
- **`statfs` reports 1 KiB blocks** (a large record's region, what a file costs), not the erase
  block. Files' space check counts a folder as one such block.
- **SDK 0.10:** `FW89_NAME_MAX_DATA` is 126; names on `/data` fold case (one file, kept in the
  case last given); folders cost no flash block of their own, so apps may make folders. Jar names
  stay at `FW89_JAVA_NAME_MAX` (39). A rename onto a taken name is refused, as the phone's
  firmware does (D28), and `lib/safefile` removes the old version before it renames: the safe
  update scheme of D28 stays.
- **syslog writes each message whole:** a board channel (`src/fw89_syslog.c`) writes each
  buffered message (`CONFIG_SYSLOG_BUFFER`) to `/dev/console` in one write, so the serial
  driver's transmit lock keeps lines of different threads apart and adds the CR. Before the
  channel is registered, and from interrupt context, the default `up_putc` path remains, which
  now adds the CR itself.
- **Tests:** `test/emu/nor_data.py` runs the `/data` acceptance steps on the default debug image;
  `test/emu/ramboot_test.py` runs RAM boot's.

**MIDP and Java.** *Why on `/rom`* (2026-12-10): the owner's S75 RAM boot (FFS_0 with 45,281
records) could not copy FW89's MIDP jar to `/data` at the start, and no MIDlet ran; a write into a
nearly full stock volume costs far more than its size (sieffs places each record in the fullest
block it fits, B1, and keeps the stock firmware's room rule, W6).

- **FW89's MIDP 2.0 classes are on `/rom` in every image**, not on `/data`: `tools/romfs.py` makes
  a ROMFS image of `build/midp20/midp20.jar` that `services/init` links in, and the board mounts
  it read only on `/rom` (`os/nuttx/boards/pmb887x/src/fw89_rom.c`, `CONFIG_FS_ROMFS`) through
  a RAM disk over the image's own bytes, read in place: from the flash in a flash image, from
  SDRAM in a RAM boot. `JAVA_MIDP_JAR` is `/rom/midp20.jar`. A RAM boot copies nothing, and
  `fw89.py flash` doesn't add the jar to the data image. Console: `rom: /rom romfs, <k> KiB`,
  `fw89_main: midp <k> KiB in /rom`.
- **A MIDlet's heap** is probed from 6 MiB down to 3 MiB with 1.5 MiB kept free beside it for
  the VM and the running services (with 512 KiB a 6 MiB heap on the S75 starved the GSM stack,
  [ramboot.md](ramboot.md)). For fragmented memory after video, 2 MiB is tried only if all
  capacities from 6 through 3 MiB fail (owner, 2026-12-13; this changes the launch minimum
  only; [Java heap sizing](java.md#midlet-heap-after-video-playback)). On the SGOLD phones
  (owner, 2026-12-17, accepted on condition of a measurement) the native reserve is 1 MiB and
  1.5 MiB (the stock S66's 1500 KiB) is tried after 2 MiB; the S66 RAM boot, 3.1 MiB free, gets
  2 MiB, the flash image 3 MiB. The condition: cap the heap at the stock's 1500 KiB if a heavy
  MIDlet's peak native use came within 25 % of the reserve. Measured: at most 180 KB (Rayman
  Raving Rabbits; 1.0 MB free after the VM starts on the RAM boot, 1.18 MB on the flash image),
  so the sizing stays ([java.md](java.md#midlet-heap-on-the-s66)).
- **Java's folders** (owner, 2026-12-17). Games go into `Java/<Game name>/` (the `.jar` and `.jad`),
  on the phone (`/data/Java`) and on the card (`/card/Java`); FW89 makes only `Java`, never the
  stock `Games` or `Applications`, and still reads the stock layouts (SGOLD2: `Games/<Name>`,
  `Applications/<Name>`; SGOLD: `Java/jam/Games`, `Java/jam/Applications`), names matched
  ignoring case. FW89's own Java files (record stores, options, developer switches) leave the
  user's folder for `/data/fw89var/java` (D113); *owner: no migration* from earlier folders, as no
  image had been released. Files installs a jar into
  `Java/<MIDlet-Name>/`. Details: [java.md](java.md), "Where to put games".
- **Java's system properties** (owner, 2026-12-17, on a static scan of 5,776 MIDlets).
  `microedition.platform` stays `FW89 (phoneME CLDC HotSpot)` and never changes once shipped
  (Mobipocket Reader binds its books' DRM to it); a suite gets the phone's own
  `SIE-<model>/<version>` by its "Phone name" option or a `FW89-Platform: siemens` property,
  in the manner of `FW89-Keys`. `com.siemens.OSVersion` answers every suite with the phone's
  newest stock version (null stopped MicroReader and Slovarik at start), and Bombus and its mods
  get the Siemens key set, as they switch to their Siemens profile once it has a value.
  `microedition.encoding` is `ISO8859_1` (the stock's, phoneME's fast path); `microedition.locale`
  stays `en-US`. Details and measurements: [java.md](java.md), "System properties".
- **Tests:** `test/emu/ramboot_test.py` fills a copy's FFS_0 first (EL71, S75; about the owner's
  45,000 records on the S75, 300 KiB free; `test/emu/sieffs_fill.c`, built at test time), checks
  that MIDP is on `/rom`, runs a MIDlet of the phone's own `/data/Games` on it (`fw89 java
  midlet PATH`), and last fills `/data` until a write is refused with `ENOSPC`, printing how much
  fitted. `--stock-data` leaves the FFS as it is; with `--ballast KIB` (2026-12-20, check.sh's
  S68 and `--stock-data` runs) the steps on a full `/data` start from the phone's files plus 64
  KiB files added on the host until KIB are free ([ramboot.md](ramboot.md#ballast)); the owner
  accepted that coverage on 2026-12-20 ("Yes") and kept the fill to the volume's end in the steps.

## D69. The S68 is the third board

*Owner, 2026-12-10: "FW89 on the BenQ-Siemens S68, first in the emulator".* The S68 is a board,
not a build option (D66): `boards/s68.toml`, `tools/fw89.py --board s68`; it shares the
132x176 image with the S75 (D84). Facts: [hw/board-s68.md](hw/board-s68.md).

- **An ELKA phone with the S75's screen size.** Flash, bootcore, kept regions and the EBU sequence
  are the EL71's (but for the burst timing and the flash's RCR); the flash map is the EL71's. The
  UI uses its 132x176 layouts and resources, as on the S75.
- **No memory card.** The phone has no slot. The overlay says `[card] slot = false`: `FW89_BOARD_HAS_CARD` 0, `platform/sd` finds no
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

- **The running clock stays 208 MHz (D65)**, or the user's cap ("The cap" below). Only the idle
  thread lowers it: NuttX's `up_idle()`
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
- **The SIM at any cap** (owner's plan, 2026-12-11). **The lift:** `CPU_CLIENT_SIM` is the one
  request that raises the running clock, not only the waits. platform/sim asks for 104 MHz from
  the start of each ATR and APDU to its end, and the running level is the cap or that request,
  whichever is higher (`cpu-info: clock cap=52 run=104` during an exchange). **The interrupt:**
  hal/src/sim unmasks the module's ERR and OK interrupts as the stock does (IMSC = ERR | OK,
  gsm-l1-calibration.md facts 12 and 15). The handler moves each received byte from RXB to a
  512-byte ring, and the reader sleeps on a semaphore, so a held-off reader loses nothing and a
  byte that arrived is never failed by a timeout seen after a preemption. The module has a DMA
  request for OK (DMAE), but the stock doesn't use it for the SIM, and one interrupt per byte at
  about 7 kHz is cheap. 8 boots at once at 104 and at 52 MHz on each board had no SIM reset (48
  of 48). The emulator's card waits for RXB to be read, so it can't show an overrun
  ([emu-gaps/2026-12-11-sim-card-waits-for-rxb.md](emu-gaps/2026-12-11-sim-card-waits-for-rxb.md)).
  *History:* the SIM's T=0 bytes were first polled with interrupts on (one every 118 µs); a
  longer preemption lost one, layer23 reset the card and a mandatory file failed ("SIM failed,
  replace SIM"), which kept 52 MHz out of Settings until both fixes.
- **What the cap costs** (emulator, EL71 debug; clocks.md "The running clock's cap"): at
  **104 MHz** `telephony.py --both` (registration, number, GPRS, a call, GPRS again) and audiod
  pass as at 208 MHz, and Java runs at half the speed (a minimized tick MIDlet's 100 ms ticks
  take 210 ms: the debug VM needs about 80 % of 208 MHz). At **52 MHz** GPRS after a call fails
  on all three boards (`telephony.py --both`, 3 of 3; D65), and the ARM decoders need up to 57 %
  of real time (AAC) before layer 1's share.

- **Proof:** the clock HAL suite (all levels, restore before the handler, SDRAM contents), the
  host test of the policy, `test/emu/cpu_test.py` (idle residency, off/on, audiod's request
  without underruns), `test/emu/java_hidden_test.py` (javad's request gone while a MIDlet is
  minimized, its waits at 6.5 MHz and its own thread on time; 52 again, keys and frames once
  back), the telephony run (registration, location update and PIN pass; GPRS after
  a call fails in the emulator whenever the CPU clock changes,
  [since found to be FW89's own uplink stall](emu-gaps/README.md#not-emulator-gaps),
  not worked around). The emulator models neither current nor SDRAM self-refresh
  ([emu-gaps/2026-12-10-sdram-self-refresh.md](emu-gaps/2026-12-10-sdram-self-refresh.md)):
  the saving and the self-refresh are proven on the owner's hardware (clocks.md, "Hardware check
  for the owner").

## D71. PC file access: the Siemens OBEX server on the cable's port

*Owner, 2026-12-10: "OBEX compatible with Siemens"; the stock phones' PC tools must browse, read
and write FW89's files; sieobex is the test client against FW89 and the stock.* Details and the
measured stock behaviour: [obex.md](obex.md).

- **Transport: the data cable's serial port only,** at 115200 from the start, and faster for a
  session through `AT+IPR` (D128, D129). OBEX over Bluetooth and IrDA is not covered.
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

*Owner, 2026-12-11: a screen-size policy (centred, scaled or full screen), documented; then "Yes,
center the games."; 2026-12-17: "For games that require smaller screens, can we stretch them to
full screen (or close) on 240x320", per game, fit with the aspect kept by default (the
"Scaling" item below).* Details: [java.md](java.md), "Screen size".

- **Facts.** The stock EL71 gives a canvas 240x264 in normal mode and 240x320 in full-screen
  mode; the S75 gives 132x154 and 132x176 ([java-siemens-keys.md](java-siemens-keys.md)).
  Of the 172 games that worked in the corpus sample on the EL71, 24 draw over the whole screen
  and 61 over most of it. 87 draw only a top-left area sized for another phone (176x208,
  132x176, 128x160, 128x128, 101x80). Of those 87, 49 never ask for the canvas size, and 38
  ask and draw small anyway. Of the base sample's 231 jars, 87 never call `getWidth()` or
  `getHeight()` of a canvas (the jar scan below).
- **Decision: a canvas is shown in a window of the screen, centred, the rest black.** Each
  suite has a "Centre on screen" option (Java, Options on the list; kept per suite in
  `/data/fw89var/java/options`, D113; `fw89_java_options_set`, SDK 0.15):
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
  (centred at the game's size, unscaled). *Owner, 2026-12-17:* Fit stays the default but takes the cheap resize,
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
The midi bank already exists in the DSP, so play it the same way stock does."*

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
- **The bank is the owner's, never committed** (as D19's other stock blobs). Every image and RAM
  payload carries it, bundled at build time from `FW89_FULLFLASH_<PHONE>` (D124; owner,
  2026-12-14: "midi should be included by default (from Siemens bank)"); `midi.c` reads only
  that copy (no stock region, no search of the stock firmware, no run-time SHA-256).
  `fw89.py flash` and `run` still write the bank into the stock region unless
  `--no-stock-midi-bank` (fw89img's own `--stock-midi-bank` stays explicit), but nothing reads
  it at run time.
- **When** (*owner, 2026-12-11: the look-up "must not run at start. Postpone it until the first
  MIDI is played, then cache the result for the session"; it must not block the UI or audiod's
  other work, and without a bank every play must fail quickly*): the first MIDI track starts the
  look-up on a low-priority audiod thread and waits for it; the result, or its absence, is kept
  until the next start (doc/audiod.md "MIDI").
- **One sound at a time.** The synth and the PCM path share the DSP's audio path; a MIDI track
  is audiod's current track, so a game's sound replaces the music, and a sound a game starts
  takes the synth from the one playing (that player hears `STOPPED`).
- **Calls.** Layer 1's traffic channel claims the DSP's XRAM (`dsp_xram_claim()`). The synth's
  buffer (D:4B6D–506C) is outside the areas the stock call code writes, but a call with MIDI
  was never traced, so MIDI stands aside while a claim is held. A ringtone before the traffic
  channel is not affected.

## D76. Pictures: small decoders behind one streaming scaler, nine formats

*Owner, 2026-12-11: "an image viewer for file explorer. Support as many formats as reasonably
possible without using up too much flash space. At minimum png, gif, jpg, webp", with the owner's
rounds of 2026-12-11 to 2026-12-13 below.* Details: [mediad.md](mediad.md), "Pictures"; the
viewer's screens: [ui/README.md](ui/README.md), "Pictures".

- **Decision: one decoder per format, the smallest that is maintained, fuzzed by others and
  streams where it matters**, behind `mediad/picture.h` (SDK `fw89/picture.h`, 0.18):
  - JPEG: libjpeg-turbo (below).
  - PNG: FW89's own row decoder on miniz's tinfl (4.2 KB), since lodepng (in the image for
    covers, 20.9 KB) and stb_image both inflate the whole file into memory first.
  - GIF: FW89's own (`gif.c`, MIT), below.
  - BMP, TGA, PNM: stb_image v2.34.
  - WebP: SimpleWebP (25.8 KB, lossy and lossless; animated WebP refused).
  - WBMP, ICO/CUR: FW89's own (0.4 KB; an ICO's entry goes to the PNG or BMP decoder).
- **Memory first:** sides past 16384, more than 64 MP streamed or 4 MP decoded whole are
  refused before anything is allocated ("Picture too large"). A decode's estimate must fit in
  one free block with 1.5 MiB more free anywhere (NuttX's `mallinfo`; `pic_room` and
  libjpeg-turbo's hooks): a single block of estimate plus 1.5 MiB, which a heap cut into pieces
  lacks, was the likeliest cause of the owner's RAM boot showing "Not enough memory" for every
  GIF. Every decoder feeds one row-streaming box filter, so only the copy that fits the box
  stays.
- **Rejected:**
  - libwebp 1.6.0 (decoder only, 53.0 KB: 28 KB more than SimpleWebP). It is the better
    fuzzed one and the way back if SimpleWebP shows more bugs (one was found here, below).
  - jebp (5.9 KB: no lossy VP8, no extended VP8X files, no colour-indexed lossless), gifdec
    (9.0 KB for GIF alone), uzlib (2.4 KB, less fuzzed than tinfl), stb_image's PNG (8.8 KB,
    and whole), PSD and PIC (26 KB; no one copies them to a phone).
  - LVGL's decoders: `services/` may not use LVGL (architecture §2), and they decode whole.
- **Upstream bugs found by the fuzz, patched in `third_party/` (PROVENANCE):** SimpleWebP's
  `proxy_read` read past its buffer at the end of input; stb_image 2.34's progressive JPEG
  early-out (commit 3f9200a) fails valid progressive JPEGs with "bad huffman code" (reverted).
- **Thumbnails** in Files are not part of this: they would cost a decode of every picture of
  a folder (seconds for a large photo on the phone) and a cache like mediad's `thumbs.pack`,
  about 2.6 KB a picture at 36x36 on the EL71.

**JPEG through libjpeg-turbo** (owner, coordinator, 2026-12-11). Photos from a Siemens phone's
own camera (1280x1024 baseline) showed "The file is damaged or incomplete" with TJpgDec: they have
one Huffman DC/AC table pair (id 0) for all three components and component ids 0, 1, 2, and
TJpgDec takes chroma's tables from id 1 whatever the frame says (`JDR_FMT1`). Rather than patch
TJpgDec, the owner chose the decoder every other JPEG reader is measured against:

- **libjpeg-turbo 3.2.1, its libjpeg API decoder only** (`third_party/libjpeg-turbo`,
  PROVENANCE; IJG License): 8-bit samples, baseline, extended and progressive, Huffman and
  arithmetic, every sampling, CMYK and Adobe's inverted CMYK. No SIMD (none for the ARMv5TE), no
  encoder, transcoder, TurboJPEG API, 12/16-bit or lossless. It is the one JPEG decoder for the
  picture viewer and wallpaper, covers and folder thumbnails (`mediad`) and Java's
  `createImage`; TJpgDec and stb_image's JPEG are gone.
- **Flash:** ARM code at -O2 (smaller than Thumb-1 at -Os here), the release image +87 KB net.
- **Memory:** FW89's hooks for its memory manager count a decode's heap and hold it to a cap:
  `PIC_JPEG_HEAP` 16 MiB for pictures, 1.5 MiB for covers and thumbnails (mediad's counted
  allocator), 4 MiB for Java. A progressive file's coefficients (about 3 bytes a pixel) must
  also leave 1.5 MiB of the heap free. It decodes at the smallest M/8 scale that covers the
  box, with the fast integer IDCT and plain upsampling, so a baseline photo of any size costs
  its MCU rows: 125 KB peak for 12 MP on the EL71. The viewer takes that scale's RGB565
  straight from libjpeg-turbo (`PIC_OPEN_NATIVE`, SDK 0.32) and shows a camera photo's Exif
  thumbnail at once (`PIC_OPEN_PREVIEW`).
- **Too large:** a progressive photo past the cap or the free heap shows its Exif thumbnail,
  marked as a preview (a toast, and *Shown: Its preview* in Info); without one, "Picture too
  large".
- **Damaged data:** errors return through setjmp/longjmp (FW89's own for the phone, since
  NuttX has none here and GCC's builtins don't interwork with the Thumb callers), never
  `abort()`; warnings don't fail a decode, and rows decoded before an error stay shown, the
  rest grey. Exif orientation as before.

**GIF, speed and zoom** (owner, 2026-12-11, round 2: "GIF files on EL71 RAM boot all show not
enough memory", "it takes 4 seconds to load images from phone camera", "the center key in image
viewer [should] zoom in, or zoom out if already zoomed in" and "zooming in reopens again";
confirmed 2026-12-12; keys changed 2026-12-13):

- **GIF is FW89's own decoder** in place of stb_image's, which took 12 bytes a pixel and the
  whole file (16 MB for a 2000x2000 still). A still streams its rows into the scaler (an
  interlaced one in bands of 1 MB, the file read once a band), an animation keeps one RGB565
  canvas of its size (animations past 4 MP: "Picture too large"); memory follows the picture,
  never the file or its frames.
- **Nothing slow on the UI thread:** the probe and the folder's listing run on threads; decodes
  run at priority 95, below the UI and powerd (100); the progress dialog shows only when nothing
  is on screen and redraws at most every 250 ms (a decode in memory-timing mode had starved
  powerd until the watchdog switched the EL71 and the S75 off). The pictures before and after are
  decoded while idle and up to 640 KB of fitted copies kept: stepping and coming back show them
  at once.
- **Keys:** Centre toggles between Fit and 1:1 (2:1 for a picture that fits); `7` zooms in step
  by step and `*` out, through Fit, its doublings, 1:1 and 2:1; `#` toggles full screen (owner,
  2026-12-13), with `9` as an alias (and Options).
- **Zoom never reopens:** a zoom draws the fitted copy enlarged at once, then a sharper copy
  decoded behind it (no dialog) replaces it: the whole picture when it is at most four screens,
  else a window of 1.5 screens around the view (`crop`, SDK 0.32: JPEG skips the columns and
  rows outside it), decoded again when a pan leaves it. For a 12 MP photo, 1:1 shows its own
  pixels.
- **Measured** in the emulator in memory-timing mode (`PMB887X_MEMORY_TIMING=1`, `fw89 pictures
  state`): the owner's 1280x1024 photo (no Exif thumbnail) 1.21 s on the EL71 and 0.83 s on the
  S75; Centre 1:1 at once (drawn in 100 ms and 30 ms), sharp after 0.47 s and 0.32 s, back to Fit
  at once; a step to a kept neighbour at once. 12 MP baseline: its thumbnail at 0.16 s and
  0.23 s, the whole picture at 4.05 s and 4.14 s, 1:1 sharp after 1.57 s and 1.34 s.

## D77. Video: FFmpeg whole, the sound through audiod

*Owner, 2026-12-11: "A: FFmpeg whole"*, after the survey
([spikes/S-video-decoders.md](spikes/S-video-decoders.md)). The same day, on the brief's questions:
the licence comes after performance, compatibility and quality, and LGPL FFmpeg is fine; when
decoding is too slow, drop frames and keep the sound in sync and continuous; the formats are
3GP, MP4/M4V, AVI, FLV and MKV/WebM with H.264, H.263, MPEG-4 Part 2 (Xvid, DivX), MJPEG and
VP8, and AMR-NB, AAC, MP3 and PCM/ADPCM sound. Round 2 (owner, 2026-12-11, from the owner's own
files): "full FFmpeg", sound decoded in the player for what audiod can't, "never get stuck", the
CPU at 208 MHz while playing, and a full screen with nothing over the picture. Round 3 (owner,
2026-12-11, from the real EL71): "a couple say too large and everything else is really laggy
except for Prostokvashino. Also pressing # rotates the screen wrong way. the flv file crashed
the phone". Details: [video.md](video.md).

- **Decision: FFmpeg 9.1's libavformat and libavcodec, one copy for every container and video
  codec**, vendored as the subset that is compiled (`third_party/ffmpeg`, PROVENANCE), with
  FW89's patches (8-bit H.264 only, no log text, a macro clash with NuttX's headers, no
  network-sized I/O buffer for local files, 8-bit HEVC, transforms limited to 8192 points,
  FLV's resync window of 64 KiB, …; the list is in PROVENANCE).
  - Not the survey's recommendation (B: libavcodec with FW89's own MP4/3GP, AVI, FLV and
    MKV/WebM demuxers, about 300 KB less). libavformat brings FFmpeg's container coverage
    (fragmented MP4, edit lists, odd AVIs, MKV lacing and compressed tracks) and its
    fuzzing.
  - **Integer decoders only:** besides the formats above, HEVC (8-bit, `-O2`), MPEG-1/2,
    Theora; the TS, MPEG-PS and Ogg demuxers; `ac3_fixed`, FLAC and more PCM. Opus through
    libopus's fixed-point decoder (`third_party/codecs/opus`, BSD-3-Clause) and Vorbis through
    audiod's Tremor, because FFmpeg's Opus, Vorbis and AAC decoders are floating point (218,
    105 and 113 M instructions per second of stereo sound under qemu-arm, with about 140 M a
    second left on the phone). Not MP2 (230 KB of tables for MPEG-1 and DVB files).
    `--enable-hardcoded-tables` puts tables in flash. Microsoft Video 1 (16-bit) plays native
    240 × 320 at 25 frames/s on the EL71 (2026-12-13), through direct RGB565 with the same
    frame lifetime, display eligibility checks and UI fallback as direct VUY. MJPEG is
    FFmpeg's.
  - **No AAC in FFmpeg** (owner, 2026-12-14: "Solve the AAC duplication"; of the two decoders,
    drop FFmpeg's): `aac_fixed` is left out (`tools/video/vendor_ffmpeg.py`, about 188 KB). All
    AAC is audiod's decoder (D106); a video track of more than two channels plays silent (a
    stereo track beside it still plays), and Info names no AAC profile for ADTS without a
    config (TS).
  - Licence: LGPL-2.1-or-later, linked statically. The image is already GPL-2.0 as a whole
    (phoneME, D61) and AGPL-3.0 (telephony, D30), both compatible with it, and its source is
    public. Nothing is configured GPL. Every part's licence is in PROVENANCE, THIRD_PARTY.md
    and About.
- **Sound: one demuxer, audiod decodes.** The player reads the file once; its AAC, MP3 and AMR
  packets go to audiod as a *feed* track (`AUDIOD_REQ_FEED`, [audiod.md](audiod.md), "Feeds"),
  which decodes them with the decoders music uses and plays them with its mixer, volume, EQ
  and output. Opening the file in audiod as well would read the card twice and hold
  libavformat's index twice (24 bytes a sample). What audiod's decoders don't take is decoded by
  the engine (`services/video/src/pcm.c`) and fed as PCM, more than two channels mixed to stereo
  (centre and surround at -3 dB, no LFE). A sound with no decoder plays silent on the system
  clock, with a toast *No sound: <codec>*. Native FLAC in a video is decoded in the engine; the
  forced DSP decoder setting is for comparisons only (2026-12-16: in three memory-timed EL71
  tests it raised ARM busy time by 4 to 22 percentage points).
- **Clock:** the sound is the clock (audiod's position, smoothed with the system clock), the
  system clock when there is none. The sound is never held back for the picture. Feeds keep
  600 ms of PCM ahead of video decoding before the audio decoder's priority is lowered, and
  background feed fills don't count as overload busy time (a video frame can preempt one for a
  whole measurement window); file playback keeps 300 ms, and both start at 200 ms (2026-12-16,
  [audiod.md](audiod.md)).
- **Never stuck:** the player takes playable stereo over 5.1 and ignores cover pictures and
  further video streams; video it can't decode (10-bit HEVC included) is refused at once. The
  file is read through four 32 KB windows (an MP4 without interleaving made libavformat read
  2.4 MB a second).
- **Pacing and drops** ([video.md](video.md#h264-pacing), [video.md](video.md#speed); owner,
  2026-12-13, after QVGA playback on the RAM-booted EL71 showed slow motion for several seconds
  before a jump):
  - **H.264:** start dropping non-reference pictures at 20 ms late. Use measured decode time and
    reorder depth to start the next key frame early. Stop presenting pictures more than 250 ms
    behind the playback clock. If lag keeps growing past 300 ms, abandon the remaining
    prediction chain, keep the sound and playhead advancing and restart at a key frame. On very
    slow material the last timely picture can stay visible until then. While skipping the loop
    filter, try to keep 16 video packets queued so the deadline check can see approaching key
    frames even on silent clips; the packet and byte limits and the two-packet minimum hold at
    other times.
  - **MPEG-4 Part 2** without frame reordering uses the same clock-based restarts if
    consecutive pictures miss the 120 ms limit and decoding alone takes longer than one frame
    period; normal playback survives short stalls, and the normal policy is retried after a
    seek. For streams with reordered pictures in MPEG-4 and MPEG-2 the original discard
    threshold eases after one timely picture instead of twelve. The sustained overload rule
    applies to DivX 3, MS MPEG-4 v2, H.263, Sorenson and Theora too; MPEG-1 with B-frames uses
    the faster MPEG-2 recovery after a timely reference picture.
  - **VP8 and MJPEG** use clock-based key selection. MJPEG can start at any picture, so one
    decode is budgeted and the decoder stays open across jumps. The every-frame mode still
    decodes all pictures.
  - **HEVC** uses clock recovery. For HEVC and H.264, a newly selected key is drained if the
    measured cost of filling the reorder buffer would consume a whole short GOP or the 500 ms
    lead budget; the two-second key-interval limit for draining stays. For H.264 with at least
    two reordered pictures, more packets are allowed while the estimated work fits the key
    deadline, rechecked after every packet. After abandoning a prediction chain with at least
    one second between keys, up to 850 ms of lead is allowed to restart if reordering alone
    needs 500 ms. Playback resumes only at the next key after draining.
- **Speed** (survey estimates at 208 MHz, [video.md](video.md) "Speed limits"): phone videos
  (176 x 144) and QVGA MPEG-4 play smoothly on both phones; QVGA H.264 drops frames on busy
  scenes; larger H.264 and VP8 play with many frames dropped and the sound whole. The emulator
  with `PMB887X_MEMORY_TIMING=1` is taken as the phone's speed (the stock firmware's Java
  benchmark: 2223 there, 2500 on the phone with Jazelle, [hw/stock-java.md](hw/stock-java.md)
  fact 11; at most about 10 % slow for C code). Flash images run the hot code from SDRAM
  (D83).
- **CPU:** `CPU_CLIENT_VIDEO` holds the idle waits at 208 MHz while a video plays, within the
  user's cap (D70).
- **The open runs on the engine's thread;** the caller only waits for the result. (An FLV's
  probe, run on the UI thread, opened its AAC decoder and ran 5 KB past the UI thread's 16 KB
  stack into powerd's.) FW89's own stack arrays are 256 bytes or less; the emulator checks the
  stacks with FLVs nested 40 deep and 60,000 key frames, and a 40-deep MP4.
- **Full screen** (`#`): the picture alone; the time and progress bar only while scrubbing and
  for 2 s after a seek, scrub, play or pause. It turns counter-clockwise, as the stock player
  ([hw/stock-video-rotation.md](hw/stock-video-rotation.md)); landscape files turn on entering
  full screen and portrait files stay upright.
- **The SDK:** `fw89/video.h` and `fw89_app_keep_screen_on` (0.22: no backlight or keypad-lock
  timeouts while a video plays); `decoded` in `fw89_video_stats` and TS, MPEG-PS and Ogg Theora
  in the names and probe (0.26). An incoming or outgoing call pauses the video.
- **The EL71 uses the DIF colour matrix by default** (owner, 2026-12-13, in debug and release
  builds, after confirming correct colours on the phone). In the
  [EL71 hardware run](spikes/S-display-path.md#el71-hardware-2026-12-13), CPU conversion and
  scaling to RGB565 took 144.753 ms per full-screen picture on average at 208 MHz; the YUV
  sample mixed modes, so the speedup remains unmeasured.
  - Uncovered video goes straight to the display as four-byte VUY pixels. Overlays and
    full-range pictures use RGB565. The S75 and S68 keep their RGB565 default. The playback
    clock counts as covering the picture only if its band reaches the picture (2026-12-16); a
    clock entirely in the black border allows direct output during playback. Scrubbing and the
    technical overlay still use the UI.
  - If the VUY memory estimate fails, the player retries the estimate for RGB565 with the same
    safety margin. If a VUY frame allocation fails during playback, it retries with two-byte
    RGB565 pixels. Either fallback keeps VUY disabled for that open.

**Playback speed** (2026-12-19). Keep the existing decode size by default. The player's
*Smoother video* preference lets a decoder that supports it halve or quarter the picture
down to a long side of at least 160 pixels. Select the size before estimating memory. Save
the preference across files and reopen at the preceding keyframe only when the decode size
changes. S75 also offers a session-only *Direct LCD (test)* switch with the existing
visibility checks and software fallback. Leave it off by default pending physical panel
checks. On slower phones, a session-only *Compact view* (key 0) limits the display work
independently of decoder support. Preserve the default fitted view and the original file.
In Compact view on S75, lend the engine's RGB565 buffer to the ordinary panel flush
while unobscured. This uses the same visibility checks and fallback as direct YUV
without enabling the experimental colour conversion.
For native 320 × 240 playback on EL71, offer a saved *Start full screen*
preference. Apply it before layout and playback when opening a file so the
first picture already has the requested orientation. Keep # independent for
changing the current view. For a full panel of RGB565 pixels, copy the frame
into the UI cache while the LCD transfer runs. Both readers finish before the
engine reuses the picture. Mark the cache stale if the transfer fails.
Use the existing blitter for the cache copy, with a CPU copy on failure.
For Microsoft Video 1 at native size, the decoder can report the changed
blocks. Each display buffer is two frames old on reuse. Repaint the union
of both frames' changes and fall back to a full pass when that history is
unavailable or too dense. Keep the opt-in `el71-fast` preset at 25 fps
with panel rotation on the computer and mono IMA ADPCM. Keep `el71`
at 8 fps for slower playback budgets. For fast Microsoft Video 1 with
32 kHz local PCM output at 25 fps or above, read 100 ms ahead after
prefill to limit bursts of card reads. See the
[EL71 playback measurements](spikes/2026-12-20-el71-25fps.md).
For high-quality landscape playback, the opt-in `el71-hq` converter moves the
quarter turn to the computer and encodes H.263+ with mono AAC. The resulting
240 × 320 file uses native 4:2:0 row packing at full detail. Keep `--no-rotate`
available for files shared with desktop players. For Microsoft Video 1 with
locally decoded audio, limit PCM read-ahead on fast decodes. Allow clock
recovery on sustained overload with frequent keys. Resume in-place updates
at the first timely key after a stall. If the video queue fills before AAC
startup, three complete access units framed by the player suffice to open
the feed. A buffered audio read can return once the requested bytes arrive,
even when the remaining read-ahead capacity is empty. See the
[EL71 audio stall measurements](spikes/2026-12-20-video-audio.md).
For H.263 and H.264 without frame reordering, use up to three estimated decode
intervals within the 500 ms cap after abandoning a prediction chain.
Use any remaining wait before presenting the key to start its next
reference. At rates above 12 fps, `el71-hq` inserts a key at least every
eight pictures. This trades some space for shorter interruptions when
the phone falls behind. See [H.263 measurements](spikes/2026-12-20-h263.md).
The optional `el71-h264` converter targets the full panel at
12 fps, with short groups of pictures for higher rates.
See [H.264 on ARM926](spikes/2026-12-19-h264-arm.md).
See [measurements and tradeoffs](spikes/2026-12-19-video-speed.md).

**Memory** (owner, 2026-12-11: a tighter estimate, so that more videos open instead of "Video too
large"; the safety margin stays; owner, 2026-12-12: "the 1.5 MB reserve stays"). Details:
[video.md](video.md), "Memory".
- **The estimate follows the stream and FFmpeg's allocations** (`services/video/src/memest.c`).
  H.264's pictures come from its SPS (extradata, or the first packets for Annex B in AVI): the
  DPB (`max_dec_frame_buffering`, else the level's limit at this size, capped by the references
  and the reorder depth FFmpeg delays), plus 3 that FFmpeg's decoder and the engine hold beyond
  it; a missing or malformed SPS counts 10. HEVC's pictures come from the SPS's DPB. Each
  picture is FFmpeg's padded planes plus the per-macroblock tables, and the decoders' own tables
  are counted (H.264's context and PPSs, 820 KB). With VUY direct output on, the views are
  counted at 4 bytes a pixel.
- **The read-ahead scales with the bit rate:** 3 s of video (384 KB to 1.5 MB) and 4 s of
  sound (64 KB to 256 KB), queued packets counted with their overhead. The probe reads 0.5 s
  and counts no frame rate; the player allocates no second picture after the open.
- **The margin:** 1.5 MB for the rest of the phone (`RESERVE`), checked as pictures check theirs
  (D76): free in blocks of any size while the estimate is held, not test-allocated in 64 KB
  pieces; the test allocation leaves out what the open already holds of the estimate's rest
  (the engine's stack, file windows and queues, libavformat's read buffer: 237,568 bytes).
  (Accepted by the owner, 2026-12-12: "That's ok, accept", after the RAM-booted EL71 refused
  every video once the image grew by 281 KB, [video.md](video.md) "Refused again in the RAM
  boot".) The 2048 x 2048 limit stays.
- **Measured, never under:** the decoder's real peak heap on the host for 72 clips (H.264
  Baseline and Main with 1-4 references and B-frames, MPEG-4 ASP, H.263, MJPEG, VP8;
  320 x 240 to 1280 x 720) is below the estimate in every case, by 2-99 %
  (`ctest video.memory`). What opens where is the table in video.md. FFmpeg is unchanged: the
  estimate reads its state.
- **HEVC after another video** is fixed at its cause (owner, 2026-12-12): the GPRS allocations
  left between the large free blocks while a video plays. They were libosmo-gprs's RLC/MAC
  entity (123,848 bytes, made at the GPRS attach and kept while attached) and an uplink TBF's
  RLC block store (114,688 bytes). Nearly all of both was storage FW89 never uses, so they are
  made small rather than moved: an unread copy of the assignment message in the entity, and a
  block store and window arrays sized for EGPRS's sequence space, where FW89 does GPRS only
  (SieGSM's `third_party/osmocom/patches/rlcmac-dl-ass-no-copy.patch`, `rlcmac-gprs-sns.patch`):
  144 and 14,336 bytes. A pool, a fixed region or early allocation would have kept the 240 KB of
  the 6 MB RAM boot reserved; the build fails if they grow back (`rlcmac_size.c`). *The owner,
  2026-12-12:* EDGE is planned (telephony-plan G5). `rlcmac-gprs-sns.patch` then goes: an EGPRS
  TBF needs the full 1024-entry sequence space. Size the block store per TBF instead (GPRS's 128
  entries for a GPRS TBF, EGPRS's only for an EGPRS one, about 115 KB while it lasts), and
  change `rlcmac_size.c`'s limit with it, so a GPRS-only phone keeps the 14 KB store.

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
- **Faster still:** the dynamic compiler is on (D80); Jazelle is a back end off by default
  until the phone has run it (D82; the emulator has none: emu-gaps/2026-12-11-no-jazelle.md).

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
- **A way back per phone:** `/data/fw89var/java/nojit` (D113) turns the compiler off for the
  next runs.
- **A MIDlet's heap needs one block; its reserve needs only free memory**
  (`java_midp_heap_bytes()`): a long-lived block allocated during a run must not shrink the
  next MIDlet's heap.
- **The Jazelle probe** (`fw89 java jazelle probe|run`, debug console; hal/jazelle.h,
  platform/jazelle.h, internal) reads the Jazelle registers and runs bytecodes through `BXJ`
  with every exit back to the console. It ran bytecode on the owner's S75; the back end is D82's,
  off by default.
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

The licences of the alternatives are in [java.md](java.md) "M3G", "Licences".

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
- **Off by default:** `/data/fw89var/java/jazelle` (D113) turns it on for the next runs,
  `/data/fw89var/java/nojazelle` off whatever else; `fw89 java jazelle on|off|status` on the
  debug console. The default changes only after the owner's phone results: the experiments
  (`fw89 java jazelle tests|scan|preempt|selftest`) and bench.jar and JBenchmark with it on and
  off.
- **Costs:** the interpreter without TOS caching (measured in java.md "Jazelle", Costs), the
  image 14.6 KiB smaller.
- **The interpreter alone** is a check.sh test (`java-nojit`): the empty Java stack
  (`ENABLE_FULL_STACK` 0) once broke it (`newarray`'s slow case wrote over the frame's stack
  bottom pointer; fixed in phoneME, patch 0017, java.md "Jazelle").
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
- **Cost:** about 1 MB of SDRAM (1,023,648 bytes on the EL71 debug image with D81's M3G
  renderer in `libfw89_javad`), 6 KiB more flash for veneers; the idle heap on a debug flash
  boot is about 1.1 MB smaller.
- **Gain in the emulator's memory timing:** 5-15 % in video (MVI 5.8 to 6.1-6.3 shown/s, Aloe
  Vera 2.6-2.8 to 3.0-3.1, the 3GP's load 79 to 76 %), MP3 decode 4-5 %, `java_bench.py` 11 %
  on the S75, JBenchmark unchanged. The RAM boot is no faster than this (a first "4-5 times
  slower" for flash boots was measured in host time and doesn't reproduce on the phone's
  clock). The model charges a NOR line only about 1.3 times an SDRAM line, so the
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

- **The images** (`boards/images.toml`): `sgold2-132x176` (header id `132x176`) for the S75 and
  the S68, `sgold2-240x320` (header id `240x320`) for the EL71 and the E71, and `sgold-132x176`
  for the S66 (SGOLD, PMB8875: a separate installed executable for its 8 MiB RAM and
  chip-specific startup, D92, D93). Each has every feature (D66 otherwise stands) and the
  drivers of every phone in its group. Release and debug, flash and RAM-boot forms.
  `tools/fw89.py build --board sgold2-132x176`, or `--board s75`/`s68`, builds the shared image
  once and gives each phone its view of it in `build/<phone>[-debug]/`
  ([development.md](development.md#building-fw89)). Its header names the image, has hardware
  ID 0 and lists only the regions every phone of it shares, so `fw89img build-flash` takes it
  with either phone's map. The boards have the same installed layout; boot selects the display,
  keypad and audio settings using the detected board. A complete emulator flash still needs its
  own model's bootcore, EEPROM and flash map. Hardware validation for the E71 remains open.
- **The board is a table, chosen at start:** `boards/<b>.toml` is compiled into const board
  descriptors (`struct fw89_board`, one per board of the image); `fw89_board()` returns the one
  the start picked, from `hal/` upward (`hal/` stays OS-agnostic). What is fixed at compile time
  must be the same on every board of an image, or boardgen refuses it: the CPU, RAM size, panel
  size (the UI's density), backlight, PMIC and its address, flash base and size, the fw, stock,
  crashlog and apps regions, a GPIO name's pin. `FW89_IMAGE_HAS_<PHONE>` leaves out the code of
  phones an image doesn't carry; the HAL test images and host tests are one-board images and use
  it for their compile-time choices. The stock's PMIC values per PMIC type, and which types a
  board's stock accepts, are descriptor data too (`[[pmic.stock]]`, `hal/src/pmic/pmic_type.c`).
- **Detection, read-only, before any board-specific write** ([hw/boot-handover.md](hw/boot-handover.md)
  facts 22–25, 43–45; `hal/src/board/board_detect.c`, before the clocks and EBU set-up, with the
  PMIC watchdog served from the first instructions, PM_WADOG on DSPOUT1 in every Siemens base):
  `SCU_CHIPID` (SGOLD or SGOLD2); the dies' IDs and CFI sizes on CS0, CS2 and CS3, from SRAM,
  each window saved and restored, CS3 only when CS2 answers, as the stock probes; the HW_DET
  straps, read the stock's way with the chip family's numbering (400 + straps on the SGOLD2);
  the bootcore's name and version at the SGOLD2 and ELKA places. The matcher
  (`hal/src/board/board_match.c`) is pure and host-tested; no match or several print
  `FW89 <image>: Invalid HW: …; switching the phone off` and switch off, as the stock stops on
  "Invalid HW".
- **Stock data:** each phone's is bundled into the image at build time, and every phone of an
  image needs its fullflash; the image never reads it from the phone (D124). The bootcore and
  EEPROM always come from the destination phone.
- **Kept per phone:** NuttX's NSH image, the bare-metal image and the RAM-boot payloads (install
  packages), and every install step. The per-phone builds keep their board data out of the
  phone's view (`build/<phone>/gen-bare/` for the bare-metal and HAL test images; NSH and RAM
  builds have out directories of their own), so building them never changes the view's `gen/`.

**Every board the stock accepts** (owner, 2026-12-16: "I want to support every board supported by
stock on every supported phone."). What a board accepts comes from the phone's stock, read by a
tool over the owner's dumps ([stock-analysis.md](stock-analysis.md)), not from one emulator
profile or one handset.

- **SGOLD:** the straps are read after the stock's pin setup on every build, flash and RAM boot.
  A board matches on chip, flash, bootcore, the model at A0000210 and the mobile type
  (`straps & 0x1F`) its stock requires; bits 5-7 (RF, band, step-up) vary between revisions and
  are not compared. CX70's stock has no check, so any type is accepted with its model
  ([hw/sgold-hwid.md](hw/sgold-hwid.md)).
- **Checked against the stocks:** `tools/re/stock_hwid.py --check` fails when boardgen's table
  and a stock disagree; it runs as a host test when `FW89_STOCK_DUMPS` is set.
- **Flash chips** (owner, 2026-12-16: "FW89 should work with all supported chips from all the
  phones, it should be friendly to hardware modifications as long as it can support hardware"):
  a board names die layouts, not chips (`[detect] flash`): `* 64M` or `* 32M` + `* 32M` on the
  SGOLD2, `* 32M` (`* 32M` + `* 32M` on the SK65) on the SGOLD. Any die whose CFI command set
  FW89's driver programs (0001, 0200, 0002) fits, so every chip of every supported stock's table
  in a layout the phone maps, and mods from another phone's list. The EBU timings follow the
  dies, from the stocks' facts ([hw/flash-chips.md](hw/flash-chips.md) facts 5-8,
  `hal_board_flash_timing()`), not the phone; the S68's own burst values stay with the S68.
  `tools/re/stock_flash.py --check` fails when a board refuses a chip of its stock's table.
  - *Owner, 2026-12-17: "yes" (both points below).* A die outside the stocks' timing facts (another ID, or a known
    one in another position) is accepted when its command set and size fit and runs on the
    slowest asynchronous timing, CS0/CS2 BUSCON 80520637, BUSAP FFFFFFFF, no burst: slower
    code fetch, but no read configuration a chip might not have. A die larger than the phone's
    map, a die on CS3 and command set 0003 (the W18 parts of the SGOLD layout A table) are
    refused.
  - `/data` is kept only on dies FW89 can write while running from the flash: a data block
    may not share a read-while-write partition with the fw and apps regions. A die without
    partitions under the code starts without `/data` (doc/hw/flash-chips.md fact 11).
  - **The S75's S29WS256N** (2026-12-16): the timings are selected from both probed dies
    before switching clocks; the installed image sets volatile burst mode on each S29WS256N
    from SRAM and uses CS6 for commands to the second die. RAM boot keeps asynchronous access.
    The write policy for FFS is unchanged. See [stock evidence](hw/s75-flash-boot.md) and
    [S68 evidence](hw/board-s68.md).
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
  against known hashes, never committed, and bundled per phone into the image at build time
  (D124). Playback, MIDI, volume and calls (D91) make routing requests.
- **Later, the replacement:** FW89's own routing description (its own format and code, MIT) for
  the scenarios FW89 uses, written from the facts. The hardware values in it are facts (D38).
  The stock script then stays only as a test oracle: `tools/audio_scripts.py` simulates each
  scenario from the owner's fullflash and the tests require FW89's own routing to give the same
  PMIC writes and DSP commands. When that passes for every scenario FW89 uses, the script leaves
  the install packages. Tracked as task T4.6c in the roadmap.

*How "Now" is done (T4.6b, 2026-12-12):*
- **Delivery:** each phone's script is bundled into the image and RAM payload at build time
  (D124; one per phone of a shared image, hashes checked there), found at the board's `[audio]
  script` address or by the header's format words, accepted only by SHA-256 over its listed
  length. The accepted versions are those of the owner's collection with the same interpreter
  (owner, 2026-12-12: "explore the fullflashes … for other versions"): EL71 v12, v22, v31, v41,
  v45; S75 v31, v32, v35, v40, v42, v47, v52; S68 v31, v38, v47, v52
  ([hw/firmware-versions.md](hw/firmware-versions.md)). The firmware takes the accepted hashes
  from the detected board's descriptor (`fw89_board()->audio_script_*`, D84). A vkp patch can
  change bytes inside the script (firmware-versions.md fact 9): the image carries the accepted
  script of the build's fullflash, not the phone's.
- **Interpreter:** `platform/audio/route_script.c`, cross-tested against the oracle on synthetic
  scripts and about 600 scenario sequences per phone. The ASP rule and the bit 2 vote were read
  from the stock code (audio-scripts.md facts 16 and 51); the external amplifier client is
  answered at once (fact 52).
- **Wiring:** `platform/dsp/routing.c` turns the PCM player's and the synth's start, volume step
  and stop into requests. The PMIC has one owner: the script's writes go through
  `hal_pmic_script_write()`. A volume step's wait suspends the request instead of blocking the
  player (architecture.md, "Audio routing").
- **Acceptance:** test/emu/audio_route_test.py on el71, s75 and s68: every traced PMIC write and
  DSP command matched. route.c's gain tables, the personality graphs and the fixed
  hal_pmic_audio sequences are gone; the S75 headset curve is the S75 script's
  (audio-scripts.md, "FW89").

## D86. The SCCU sleep as the stock does it: a new idle level, entered only with a frame count from every client

*Proposed by T4.3c, 2026-12-12, implementing the brief ([tasks/T4.3c-sccu-deep-sleep.md](tasks/T4.3c-sccu-deep-sleep.md));
**accepted by the owner 2026-12-19: "On D86 match stock in everything".** Facts:
[hw/clocks.md](hw/clocks.md), "SCCU sleep", facts 27–47. **Built 2026-12-19 (stage 2)** with the
emulator that freezes the GSM timer (pmb887x-emu 902ba35e62): EL71, S75 and S68 sleep while
camped, `test/emu/sccu_sleep_test.py`. The amendment below says what was built and what still
differs from the stock, each with its reason.*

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

**Amendment, 2026-12-19 (T4.3c stage 2; accepted with D86, "match stock in everything").** What
was built, and each place where it still differs from the stock, with the reason:

- **Built as above:** `hal_sccu_init()`, `hal_sccu_ref_start()`/`hal_sccu_ref_state()` and
  `hal_sccu_sleep()` (hal/src/sccu, the routine in SRAM, one asm block with the stock's values),
  the idle level in platform/cpu (`CPU_SCCU_SLEEP`, not on the SGOLD), layer 1 as the client
  (siegsm's `gsm_l1_sleep_frames()`/`gsm_l1_slept()` through `l1hw_sleep_client()`), the tick
  paused (os/: GPTU0's T2A stopped, started again with a whole period and its interrupt raised,
  the missed ticks run by `tick_isr()`), `fw89 sleep [on|off]` and `cpu-info`'s `level=sccu`.
- **The set-up (differs from the text, now as the stock):** SCU_CLC = 0x200 and SCCU_SLPCTRL =
  HWACTDI first (clocks.md fact 42, which corrects fact 34); without them the reference never
  completes and the sleep starts at the frame's end with the frame interrupt pending (fact 43).
- **The screen on or off, as the stock: nothing deferred.** Until the services waited for events
  (fw89-services-events, main a78636b7) FW89 deferred the OS timers with the screen off, a
  FW89-only workaround (`cpu_sleep_defer()`, `CPU_SLEEP_DEFER_OS_TIMERS`), as their polls kept
  every sleep under 8 frames. Removed 2026-12-19: the next OS timer always bounds a sleep, and
  the phone sleeps with the screen on as well. A sleep that an OS timer ends a few frames before
  the own paging block no longer sleeps over it (siegsm 9a6892d: the block closer than the
  wake-up is received awake).
- **The OS timer client, as the stock's "NUS-Tick"** (fact 30): a sleep ends two of the stock's
  ticks (TDMA frames, 9.23 ms) before the first OS timer (`hal_os_sleep_budget_us()`; FW89 woke
  at the timer itself before), and at the wake-up the missed ticks run and the timers due expire
  (the stock adds the frames to its tick count).
- **The paging and BCCH blocks in DRX, as the stock:** after the block's first burst and again
  after its second, layer 1 asks the DSP whether it has decoded the block already, reads it then
  and leaves the other bursts to the air; otherwise it receives all four (gsm-l1-dsp.md fact 61,
  EL71 FUN_a0a6f770/FUN_a0a6f78a). The wake-up is the stock's: an empty frame, the RF
  initialisation, then the block.
  In the emulator FW89's DSP reports the block busy (status nibble 6) after the first burst
  where the stock's has it decoded (4), and decoded after the second (8): FW89 receives two
  bursts of each block, the stock one. Why is FW89's receive path (its camp gain and DSP words
  0x88/0x89 differ from the stock's, gsm-l1.md fact 27), not the sleep.
- **Differs: after the block** the stock sends BB_OFF and IDLE before it sleeps and measures the
  neighbours at every other wake-up (fact 39, gsm-l1-dsp.md fact 61's trace); FW89 measures in the
  three frames after every block and leaves the DSP in its receive state. Not yet changed: the
  stock's order of the monitors and the BB_OFF in a wake-up that measures is not traced.
- **Not in RAM-booted debug images** (`CPU_SCCU_SLEEP`, 2026-12-19): the EL71's has no SRAM left
  for the sleep routine (24 bytes short of its boot stack with main of 2026-12-19). A RAM boot
  comes over the boot box or a cable, with which the stock doesn't sleep either (fact 48); the
  flash images and the RAM-booted release images sleep.
- **The cable veto, as the stock:** no sleep while a data cable, a USB cable or a boot box is on
  the connector (`accessory_uart_peer()`); the stock EL71 didn't sleep once in 160 s with any of
  the three and slept 191 times without (clocks.md fact 48). The link needs nothing more then.
- **The paging plan** also stands with AGCH-reserved blocks (BS_AG_BLKS_RES ≠ 0, TS 45.002) and in
  limited service, where siegsm's plan had none: as the stock, whose S68 sleeps on the same
  forbidden network in the emulator (89.9 % of 120 s).
- **No stock counterpart, kept: NuttX's CPU-load count** (debug images), fed from the tick
  interrupt (`CONFIG_SCHED_CPULOAD_EXTCLK`) instead of its own timer, which forbade every sleep.
  The stock has no such count; this one only counts the sleep as idle time.
- **No stock counterpart, kept: the PMIC watchdog's lease** (hal_pmic_wdt_lease(), 5 s, renewed
  by the watchdog check every 2.2 s): FW89's hang protection (D34), which the stock doesn't have.
  A lease that runs out stops the serving for good, and its renewal runs only after the wake-up,
  so a sleep ends 200 ms before the lease would run out (HAL_PMIC_WDT_LEASE_MARGIN_US). The
  stock's own limits (450 ms, 2.2 s) apply as well.
- **Item 2 decided (owner delegated, 2026-12-19): measure, don't assume.** The sleep measures the
  real time from the GSM timer (the frames slept, TDMOUT + 1, plus the TPU counter's difference,
  fact 43) and adds to the time (hal/stm.h) only what the STM didn't count. Reasons: the stock
  assumes the STM stops (fact 30), the emulator's does (fact 44), the phone's is unknown; this
  is right whether it stops or not, and the hardware test in the task file says which.
- **Item 3 decided (owner delegated, 2026-12-19): the PMIC watchdog as the stock serves it,
  awake and across sleeps.** Before each sleep it is toggled if 450 ms have passed, and no sleep
  goes past 2.2 s after the last toggle (`hal_pmic_wdt_sleep_us()`, fact 30). Awake, FW89's
  watchdog check serves it every 2.18 s, at fixed deadlines, so that a toggle comes within 2.2 s
  of the last with the wake-up's latency (`hal_pmic_wdt_serve()`, at least 450 ms after the last
  toggle; watchdog.md facts 16–17), as the stock's 2.2 s service; the OS tick serves only until
  the check's first toggle (the boot). Until 2026-12-19 the tick toggled every 1 s. Verified on all
  three phones (fact 45, inside the emulator's 372–2954 ms window).
- **Measured** (`test/emu/sccu_sleep_test.py`, the task file): FW89 sleeps once per paging
  period with the screen off; residency against the stock's in the same run.
- **The timing across sleeps, as the stock.** Each sleep's length comes from the 32 kHz clock,
  so the phone's frame grid drifts from the cell's (clocks.md fact 46). The stock corrects it with
  its downlink timing tracking, once per paging period from the block it reads (gsm-l1.md fact
  26, clocks.md fact 47: FUN_a0a78b74, FUN_a0a78b9c, FUN_a0984810, A098489C); nothing of it is
  specific to the sleep. FW89 uses siegsm's tracker of D137's line and counts the frames a sleep
  skips towards its update (and the AFC loop's), so both still update once per paging period.
  Without it every own paging block failed after about 840 sleeps; with it none fails in 30
  minutes (EL71, S75, S68).
- **On at boot** (decided 2026-12-19, owner: "do what is best"): the timing was the only reason to
  keep it off. `fw89 sleep off` turns it off for a test or a hardware session. On a phone the
  current and the STM are the owner's tests (the task file); a phone that turns off with the
  screen off (the PMIC watchdog) would be the sign to turn it off again.

Open for the owner: the hardware tests of the task file (current, and the STM across a sleep).
The services' rework into event-driven ones (owner, 2026-12-19) is its own task.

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
  it happens. During USB mass storage this card is visible read-only (D-next).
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

Init supplies audiod with a call-state query. While connected,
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

D38 still applies. SGOLD RAM diagnostics have no persistent writes; the S66 RAM
image itself writes the stock FFS volumes as D38 allows. The requested D66 exception
is limited to staged SGOLD RAM bring-up. D83 hot-code placement needs an 8 MiB fit check before use and D89
paging depends on verified card support. Neither is assumed for the diagnostic.
Physical testing and installation remain owner-supervised and gated on emulator
qualification. See [SGOLD startup](hw/sgold-startup.md).

## D93. Per-phone Flasher kits and built-in audio

2026-12-13, updated 2026-12-16. Installed builds produce per-phone install files for the
Siemens web-tools flasher. The full application targets are EL71, E71, S75, S68 and S66.
SGOLD2 builds produce a single [compact firmware binary](flasher.md) for each supported phone
(no portable ZIPs, split writes or generated undo buffers), plus the apps area files (D114).
The S66 kit stays a separate package ([s66-flasher.md](s66-flasher.md)), because its PMB8875
startup, 8 MiB RAM target, DSP and NOR banks differ. Use the board selected by the existing
hardware probe to choose embedded resources. Screen resolution alone cannot select a driver.

This extends D19, D75, D84 and D85. The installed firmware carries each phone's verified DSP
stream, routing data, MIDI bank and temperature table (D124); the S66 uses its own stream and
route. No extracted vendor data belongs in Git. The owner permits these resources in the
install files. Never include the complete backup, calibration, user files or rollback buffers.
Preserve the bootcore, EEPROM and user volumes when installing. Installed SGOLD2 mounts
recognized stock volumes, continuing to recognize existing FW89 disks. Only entirely blank data
may be formatted automatically.

## D94. EL71 Bluetooth and Android network sharing

Bluetooth starts off. The EL71 uses USART1 for the BRF6150 and leaves USART0
available for the console. Settings controls one worker that owns the controller.
The first network profile is PAN User over an authenticated, encrypted Classic
connection to a tethering phone. Keep the PIN transient. Test on a private
virtual network before physical trials. See [Bluetooth](bluetooth.md).

Bluetooth works on the owner's EL71 (2026-12-15). The E71 has the same BRF6150 on the
same USART1 pins, PMIC OUTPORT reset and CLK32 slow clock, and its stock firmware starts it the
same way ([hw/board-e71.md](hw/board-e71.md#bluetooth)), so the E71 gets the same controls and
driver with no E71-specific step (its local name is `FW89 E71`). Each start writes one result
line (`bluetooth: controller ready …` or `bluetooth: start failed … step=…`) to the normal log,
so a release image's `dmesg.log` shows it; the `fw89 bt` commands stay debug-only.

## D95. Flash images answer the bootcore's service hook

The bootcore runs a flasher's keyless loader only when the firmware slot's hook returns the
phone's boot key ([uart-boot](hw/uart-boot.md) facts 20-27). Without it, an installed FW89 locks
out every keyless loader, including web-tools and flasher89 (the owner's S66 did after its FW89
install). The SGOLD and S75 bootcores read the header at 0xA0080100, the EL71, E71 and S68 ones
at 0xA008FE00 ([uart-boot](hw/uart-boot.md) facts 29-31, `tools/re/stock_bootsvc.py --check`
over every stock). Every flash image therefore carries the header at offset 0x100 and the SGOLD2
images also at 0xFE00 (2026-12-17); FW89's entry is at 0xA0080110 behind it. The hook returns
the boot key in place from EELITE (EEPROM block 52, or 320; it looks in each EELITE location of
its image's phones), and uses no RAM, hardware or start-up state. The hook and its code sit in
the first erase block. The kit installs the startup block and body as one file, written
upwards, and restores the startup block last. A keyless loader then connects after every step,
so an interrupted write never needs the phone's key. The bootcore still checks the key against
its own HASH, so the hook can open nothing that the phone's own key would not. Drivers carrying
a phone's key are private and are not distributed.

## D96. Erase drives on every installed image

Settings → Storage → Erase drives is on every installed image: the S66, EL71,
E71, S75 and S68. It turns the whole data
region into one empty FW89 volume, whether the phone's stock FFS or an FW89
volume was there. The same screens and the same # confirmation as on the S66
(`ui/port/sgold_format.c`); the SGOLD2 side is `fw89_data.c`. Nothing is erased
unless every volume unmounts, or if a data block is chip-protected or shares a
read-while-write partition with code FW89 runs. After it only the full backup brings back the stock files.

RAM boots and the S66 shell keep it out (build flag `FW89_ERASE_DRIVES`): a RAM
boot writes only the stock volumes, and the shell has no storage stack. SGOLD2
phones never ask at start, unlike the S66: they format an erased region
themselves, and an unknown layout still mounts nothing until Erase drives is
chosen. Tested by `test/emu/erase_drives_test.py`.

**Progress** (the owner, 2026-12-14, after the screen went dark under a static "please wait"):
on the EL71 the erase takes 157 blocks of about 1 s each, up to 4 s
([hw/nor-flash.md](hw/nor-flash.md) fact 4). The data layer erases block by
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
The debug console's `fw89 erase-delay MS` slows each block so that the test
(`test/emu/erase_drives_test.py`, on the debug image) can watch the progress.


## D97. Charge-only mode's power state and the charging log

*2026-12-14, after the owner's EL71, switched off and charging (FW89's charge-only mode), only
lost level while it charged when switched on.*

Charge-only mode sets the power state the stock has at start (`power_charge_only()`):
SUPPLY_ENABLE_1 = 0x0D ([hw/pmic.md](hw/pmic.md) fact 4; otherwise the PMIC keeps its reset
value with VREG2B and VAUDREGB on) and the clock of the DSP that isn't booted gated
(`dsp_park()`, as the stock gates it between jobs, [hw/dsp-boot.md](hw/dsp-boot.md) fact 13).
Switching on boots the DSP and writes 0x1D. The charge current itself follows the stock's
charging state machine (D98).

Since the charger and the cable share the socket, powerd keeps a charging log on the phone, in
every build: a line a minute while a charger is in, in either mode (in the logs folder, D101,
D113). It is read with `fw89 powerd charge-log` or from the data drive.

## D98. Charging follows each phone's stock exactly, with stricter faults

*Owner's decision, 2026-12-14, with D107's changes of 2026-12-17. Facts:
[hw/charging.md](hw/charging.md) facts 28–51.*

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
- a check every 5 s with the highest and lowest battery reading (H and L, measured as D107
  says), both corrected for the board temperature; a battery window of board − 3 K between 0 and 45 °C, 5 K narrower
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
- The PMIC's own events (battery overvoltage, IRQ_STATUS_2 bit 5; supply short, bit 1;
  unexpected charging, bit 2) are only logged, and CHARGE_CONTROL bit 3 cleared, as the stock
  does (fact 40; owner, 2026-12-17, D107): they don't stop charging.
- **A refused or failed write is a fault ("refused")**, and PM_CHARGE_UC goes low.
- Faults and pauses are published on `BUS_TOPIC_BATTERY`. The UI shows them as before, and the
  charging diagnostics view ([ui/README.md](ui/README.md), "Charging diagnostics") shows the
  state, the path, the code, the readings, the timer, the last fault and the last six changes.

**Not stock-exact yet, on the EL71:**
- the "busy" mapping above;
- the stock's shadow keeps the code across an unplug except for bit 4, while FW89 forgets it
  and writes again;
- the measurements' sampling (D107).

What the PMIC does with code 5 (bit 7 clear) is not documented, and FW89 does what the stock
does there.

**Amended 2026-12-19 (an E71's charger bit dropping while the current flowed,
[hw/charging.md](hw/charging.md) fact 77).** A "none" from the PMIC stops the current at once, as
the stock's state 3 does: platform/power stops the pulses and drives PM_CHARGE_UC low, and powerd
(and the SGOLD powerd) report "none" for any such event since they last looked, even if the
charger is back by then, so the charge stops and starts again after the charger's 397 ms. Before,
the pulses ran on and powerd missed a "none" followed by a "charger" within its loop.

## D99. The pulsed path's L: one reading at the end of each off period

Superseded by [D107](#d107-charging-measurements-and-the-gauge-follow-the-stocks-amc-per-mode)
(2026-12-17), with the in-pulse limit settled in D121. It was: on the pulsed path, L was the
lowest of one reading taken at the end of every off period (2026-12-14, after two hardware
charges on the EL71 ended as full at about 4070 and 4030 mV), which matches only the stock's
charge-only sampling.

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
  escape sequences are skipped.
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
  The `.old.log` names keep D97's form so Files and a PC still see `.log` files.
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
to hear (`fw89 crash-beep` on a flash image).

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
  [hw/srt.md](hw/srt.md)) changes the period per ringer note while it does. FW89's scripts
  reach bit 2 in the call scenarios; the SRT player (D105) uses the same primitive.
- **Bit-exact** (with D105): `hal_ringin_hold()` and `hal_ringin_note()` follow capcom_pwm_compute_period
  (A054D2AC), capcom_pwm_set_duty (A054D9A0) and capcom_pwm_start_timer (A054D5C0) register for
  register ([hw/srt.md](hw/srt.md) fact 22).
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
  image carries the stock's table of 42 tones (`srt-tones`), bundled from the user's fullflash at
  build time by shape and hash as the DSP stream and the audio script are (D124).
- **Why:** the stock's tones are the phone's own sounds, and its player's timing and register
  sequence are the reference for "matching the stock firmware". A tokenizer that only reported the
  commands could not play a tone.
- **Not stock-faithful yet, and said so in the code and the doc:** the crescendo table (RAM in
  the stock, not recovered: FW89 sets the gain at once), the DSP's command 7 (FW89 has no model
  of the synthesizer's tone format: a tone for the DSP alone is silent), and the loader (the
  request names the tone by number). The ringer's pitch is as the stock's arithmetic gives it
  and is only verifiable on a phone.
- **Vibration** is owned by powerd, including SRT notes, Java and SDK pulses. It serializes
  replacements, cancellation and expiry with shutdown and checks battery and board temperature
  before motor starts ([hardware](hw/vibra.md), [service](powerd.md)).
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
*D121 adds the in-pulse L with the radio on, the in-pulse limit and a rising level shown while
charging (the gauge stays as below); D126 adds the start's readings and the supply's settle time.*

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
and [S9.2](spikes/S9.2-xip-apps.md). Replaces D43's "not in v1". Implemented in the steps below
and D114–D116.*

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
  built-in command), `/app/lib` (libraries), `/app/packages` (the packages, see below),
  `/app/share/<package>/` (resources), shown in Files and, over the data cable, as the OBEX root
  folder Apps (doc/obex.md). `/app/bin` is on the terminal's PATH, by bare name.
- **bin is for what runs, packages for what installs** (owner, 2026-12-19; before, a bundle's
  head was `/app/bin/<name>.pkg89`, so bin looked like a folder of installer archives): "/app/bin
  shows only the program (<name>.elf, or the bare name), and the installable bundles appear
  separately, for example as /app/packages/<name>.pkg89. That keeps bin purely for things you
  run." And "show the packages for everything". `/app/bin/<name>.elf` is every program module
  (console or UI), a bundle's head and its other programs alike; `/app/lib/<name>.elf` every
  library. `/app/packages/<package>.pkg89` is every installed package without exception: a
  bundle, a lone program or library (a .pkg89 of its one module), one whose head is a library
  (codecs), a resources-only one, the image's default packages; listed in the order of their
  first record's install. The .elf extension stays (Files runs an `.elf`, and the terminal's
  PATH and `fw89_program_start` take the bare name as before). Opening a `.pkg89` in
  `/app/packages` shows its details (it is installed already; owner: accepted).
- **A whole package uninstalls at once** (owner, 2026-12-19, "Yes"):
  `appstore_uninstall_package` removes the package's programs and apps, then its libraries no
  other package uses, then its files once nothing of it is left; a library another package
  uses stays (and the package's files with it), and the message names it. Uninstall is offered on
  `/app/packages/<package>.pkg89` in Files (on `bin`, `lib` and `share` as before), in Settings →
  Apps (a module whose package has another name asks "Only this module" or "The whole
  package"; otherwise the whole package goes) and in the terminal: `uninstall NAME.pkg89` is the
  package, `uninstall NAME.elf` the module alone, and a bare `uninstall NAME` the package when
  one has that name (a clash with a module's name goes to the package, which holds that module
  in every package FW89 builds), else the module.
- **Running modules are closed, not refused** (owner, 2026-12-19: "Do not refuse, just close
  it"). Before an uninstall, or an install that replaces modules (an update), the store job
  finds which of the modules it removes or replaces are running, has the UI thread close them
  (a UI app as the switcher closes it, a console program stopped as Ctrl-C stops it) and waits
  up to 10 s for them to be unloaded; one that isn't is reported ("Couldn't close X: not
  uninstalled or replaced") and nothing is written. Any other running installed module still
  blocks every write ("Close X first"): a write may move any record. The app that asked (an
  installed app calling `fw89_store_run` on itself) is not closed under its own feet: it is
  refused as before. Files, Settings → Apps and the terminal are built in, and a console
  program can't type into the terminal that runs it, so none of them is ever the one closed.
  *Amended by the owner the same day, next entry.*
- **Every write closes every running installed app** (owner, 2026-12-19: "Yes" to closing the
  others too, and "let's add a warning to install screen that it will close all
  applications"). Every store job (an install, an update, an uninstall; from Files, Settings →
  Apps or the terminal; OBEX's Apps folder is read-only and writes nothing) first closes every
  installed UI app and console program that runs (`appstore_running`), the same way and with the
  same 10 s wait as above ("Couldn't close X: nothing was changed" if one doesn't go), then
  writes. FW89's own apps are not installed modules and are never closed (the image's packaged
  apps, such as Music, are installed and are). Still refused with "Close X first": an app that
  started the job with `fw89_store_run` and that the job removes or replaces (no installed module
  can call the store today: store.h isn't exported). *Amended the same day (next entry): what
  in the image holds an installed library is stopped too, not refused.* An app that asks for an
  install of something else (none can today; the path is the same for a built-in app opening
  Files over a running installed one) is closed with the rest: the job's poll timer belongs to
  no app, so the write completes, and its result comes as a toast when the dialog's screen went
  with the app. Files' install and uninstall confirmations and Settings → Apps' uninstall one
  say it first: "Closes running apps first: Counter, Music." (the installed apps and programs
  running now, by title), or "Closes all running apps first." while none runs
  (`fw89_store_close_note`); the terminal's `install` and `uninstall` print "Closed Counter"
  before the result (`fw89_store_job_closed`). To fit the S75's dialog, the install
  confirmation's text lost its first sentence ("It goes into the phone's apps area…"; the
  free space line says as much).
- **A write stops what holds an installed library** (owner, 2026-12-19: "No need to refuse, just
  stop the music"). After the apps are closed, a store job stops what in the image itself still
  holds an installed library, then writes. The store knows the holders by the ops it gives each
  service (`core_library_open`): audiod's decoders (the codecs package: Ogg Vorbis, AMR-WB) are
  stopped by mediad's new `MEDIAD_REQ_STOP`, which stops playback where it is and keeps the queue,
  its track and the position for `MEDIAD_REQ_PLAY` (Play on the idle screen, the media key,
  Music), then audiod's stop for any other client's stream; javad's VM by `JAVA_REQ_STOP`; a video
  plays only in an installed app, so it goes with that app. The same 10 s wait follows; a holder
  that doesn't let go is reported as an app is ("Couldn't close music: nothing was changed").
  Playback that holds no package (MP3, AAC, FLAC, the image's decoders) goes on through a write.
  The confirmations name the holders after the apps: "Closes apps and stops playback first:
  Counter, music." (labels: music, video, Java app); the terminal prints "Closed Counter;
  stopped music" (or "Stopped music"). The self-removal refusal stays. To fit the S75's dialog
  with that line, the install text is now "Install only packages you trust." and the uninstall
  text "Libraries that nothing else uses go with it."
- **An .elf runs, installing is asked for** (owner, 2026-12-19: ".elf files when used from Files
  app and terminal run by default, and in Files install is an option"). Files opens any .elf
  (/app/bin, the card, /data, anywhere) by running it: a UI app opens, a console program runs in
  the terminal, a library says so. Install is in an .elf's and a .pkg89's options outside
  `/app` (opening a .pkg89 there still asks to install it); in `/app` nothing offers Install, and
  `/app/bin/<name>.elf` runs the installed module. The terminal runs a path to an .elf
  (absolute, `x.elf` or `./x.elf` from its working directory, where a file hides an installed
  program of the same name) and an installed program or UI app by its bare name, with or
  without `.elf` (a built-in command wins); a UI app opens on its own. Installing stays the
  explicit `install FILE`.
- **Reading /app gives the package back** (owner, 2026-12-18; before, a file read as its raw
  record, which installed nowhere). A module is `/app/bin/<name>.elf` (`/app/lib/` for a
  library); a package is `/app/packages/<name>.pkg89` with its modules, its `share/` files and
  LICENSES.txt (amended 2026-12-19 above: before, a bundle's head was `<name>.pkg89` in bin or
  lib in place of its .elf). The file is made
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
`FW89_AUDIO_S66` or `FW89_FULLFLASH_S66`); without a donor the build fails (D124). The stock's
copies are never read. The S66 storage no longer depends on them:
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
`sdk/src/store.c`): its own thread at priority 55 (80 until D143), below the UI and the log writer,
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

*Amendment, friendly names (owner 2026-12-19: "Let's also show packages friendly names in the
app list").* A module's manifest may carry a `title=` record (`FW89_TITLE` or `fw89pkg.py elf
--title`), and a package's friendly name is its main module's: its first program or app, else its
first module. `fw89pkg.py pkg --title` writes it into that module and copies it into the package
manifest as a `title=` line; the store gives the line back in `/app/packages/<name>.pkg89`. The
record lives in the store's copy of the manifest, so nothing new is stored, and firmware without
it ignores it (SDK 0.54). Settings → Apps, the Apps menu, Files' install and uninstall
confirmations and Files' Info show the title, else the id (`fw89_store_title`); the id stays in
the package's details, the terminal and the logs. The image's packages take theirs from their
CMake rules (`fw89_package_title`): an app's English `[app] name` from assets/strings/en.toml, a
library's text beside its rule. Titles are English only and shown in every UI language (owner
2026-12-19: "Only English names for packages"); the first version's `title.LANG=` records,
`FW89_TITLE_IN` and `--title-lang` were dropped before anyone used them, still SDK 0.54, and a
`title.LANG=` record is now an unknown key the phone ignores. Not chosen: a separate resource in
the package (the store keeps modules, not package manifests), titles in the zip manifest alone
(lost at install), translated titles (the owner's choice).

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

**When /data isn't mounted** (*owner, 2026-12-18*, after an S75 whose /data didn't mount kept no
log at all):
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

*2026-12-18, fw89-packages (D111 step 4), not yet on hardware; amended the same day by the owner
(flash map 4: one apps area per phone, the one after the core image, the second apps range to
/data; the same rule on the SGOLD; the SGOLD apps area cached).*

- **NewSGold flash maps** (`boards/*.toml`): `fw` is 0x80000–0x800000, an apps region `apps_low`
  follows (0x800000–0xF80000), the stock region and crash log stay where they are.
  - **S75 and S68, map 4:** `apps_low` is the one apps area; the data region starts at
    A1000000. With FW89's own disk (FLASHMAP_SINGLE) /data is 8 MiB larger than on map 3; with
    the stock layout the 8 MiB stays unused, never written (`fw89_data.c` `writable()` lets the
    stock layout write only its volumes, which keep their fixed addresses). **An FW89 disk from
    map 3 grows, no reformat:** at mount, when the whole region identifies as nothing but the
    region from A1800000 on is FW89's FFS_0 disk and the head carries no volume label
    (`flashmap_grown_head()`), the head's blocks that aren't erased are erased and the mount
    formats them into the disk (sieffs formats any block on its way to its label, and any number
    of them is FW89's disk, `flashmap_identify`). A cut of power repeats it at the next start.
    Host tests: `test_flashmap` (`test_grown`) and `test_sieffs` (`test_grow`, both layouts,
    every file intact, the new space usable).
  - **EL71 and E71, map 3 for now (option a):** they keep `apps` (0x1000000–0x1800000) as a
    second span until the release image of `sgold2-240x320` fits the 7.5 MiB fw region.
    `[flash] image_into_apps` lets the image run past 7.5 MiB with a build warning; the first
    span then starts at the erase block after `_fw89_image_end`. **The switch:** when the
    release image fits 7.5 MiB (FFmpeg out of it, D111's order), the EL71/E71 maps go to map 4
    like the S75, with the same growth of an existing disk.
  - A release S75/S68 image over 7.5 MiB fails the build; debug images (emulator only) may run
    into the apps area on every NewSGold board (`boardgen.py --image-into-apps`, passed by
    `fw89.py` for `--debug`). Image headers list only the regions an image places (fw, apps,
    stock, crashlog); only tools read that table.
- **SGOLD** ([hw/sgold-flash.md](hw/sgold-flash.md) facts 8 and 9): one apps run per layout, D111's
  window minus every block the stock partition table lists (EXIT included), the sectors holding
  the table, and reserved sectors (`tools/re/stock_volumes.py layout()`, `--check` over every
  local SGOLD dump, `disk_problems()` for the disk; `tools/sgold/full.py --after-run` allows the
  apps area's changes).
  - **Layout A** (S65, S66, SP65, CX65, CX70, M65, C65, C6V, C72, SL65): 1000000–17E0000
    (7.875 MiB), on the stock layout and with FW89's disk alike. The S66's audio sectors
    1180000–11C0000 are not reserved: every image carries the DSP stream and route (D124), and
    no flash address in that range is left in the firmware but the NOR guard's and the MMU
    table's (checked 2026-12-18). The MMU maps A1000000–A1FFFFFF and A0220000–A025FFFF uncached
    and writable at start (the CFI guard keeps EEFULL): the same addresses are apps area on one
    layout and a disk on the other, so the static table can't tell. A pooled S66 has no apps
    area (the pool owns those sectors).
  - **Layouts B** (C75, ME75, CF75, CX75, M75, SK65): A0000–200000 and 220000–7E0000
    (7.25 MiB); layout B's table lies at 0x21CBF4, so 0x200000–0x220000 stays out. FW89's
    body's end to the first stock FFS block goes to FW89's disk and stays unused with the
    stock's volumes.
  - The SGOLD crash log's sector (D117: layout A 0x17E0000–0x1800000, layouts B
    0x7E0000–0x800000) is outside the apps area, so that writer and the store never share a
    block.
  - **The SGOLD apps area runs cached** (*owner, 2026-12-18: "Cache SGOLD apps"*), as on the
    NewSGold. Once the storage has found the layout (and the disk is not the S66's old one), it
    calls `memprot_flash_cache()` for each apps run: the pages become read-only, write-back
    cached, a code bank like the NewSGold's fw and apps regions. The installer's writes go the
    NewSGold's way (`one_block()`, the same code on both): `memprot_flash_open()` drops the
    block's D lines, remaps it uncached and writable and flushes the TLB, so no cached line
    covers the block while the driver polls its status; `memprot_flash_close()` maps it back
    cached read-only, drops its D lines again, invalidates the I-cache and drains the write
    buffer. The rest of the partition is not read meanwhile: the store refuses writes while a
    module is open, and `/app` reads take the store's lock. Both phones have the ARM926EJ-S,
    with the same cache operations (c7 c6 1, c7 c5 0, c7 c10 4). The crash log sector and the
    disk's runs stay uncached and writable (sieffs and the crash writer write there with status
    reads). The S66's old disk keeps the range uncached. Cost: one coarse table for the MiB the A
    run shares with the crash log, three on B (the MiBs it shares with the disk, the table and
    the crash log). Not measured in the emulator: its memory timing charges code from uncached
    NOR like cached code
    ([emu-gaps/2026-12-06-memory-timing-uncached-code-fetch.md](emu-gaps/2026-12-06-memory-timing-uncached-code-fetch.md));
    the phone benchmarks decide, with the 3 % rule as before.
- **Pieces:** the firmware cuts the spans at the chip's read-while-write partitions
  (`fw89_apps_flash.c`, `apps: piece` console lines). A piece whose partition is all apps area is
  writable at run time. A partition that holds code (fw, or the image's tail in the apps region)
  or EELITE is "flasher only": programming there would turn those reads into status reads, so
  only the flasher fills it and the store runs records there in place but never writes them. The
  stock region and the crash log don't make a partition flasher only: FW89 doesn't read the stock
  region at run time (D124) and the crash log is written only by the stock or at a crash. A
  partition another writer shares (/data, a stock volume) is left out. The S75's apps area is
  all writable with a release image; the S68's (8 MiB partitions like the EL71) while the image
  fits partition 0; on the EL71/E71 both spans are writable once the image fits the fw region,
  as it has since D131.
- **The kit** writes the core image (never reaching the apps area) and the apps area as one
  erased file per contiguous run, `..._Apps<n>_From_<addr>.bin`, as `fw89.py flash --apps-out`
  makes them: no file covers the stock region, the crash log or any other region, so the crash
  log is kept for the stock firmware (owner, 2026-12-18). `fw89.py flash --package FILE`
  installs packages into them (the kit's tool, `tools/appstore/`, is lib/appstore built for the
  host, linked against the image's own export table read from its ELF, flasher-only pieces
  first). The S66 flasher gets no apps file yet: erasing 0x1000000–0x1800000 conflicts with
  `full.py`'s checks and the undo flow.
- Not chosen: one flat apps region with the stock region moved (stock compatibility of the exit
  area, D111); writing flasher-only pieces at run time with the code running from SDRAM
  meanwhile (a stall of every stock-region read for each erase; possible later); an all-erased
  apps file (it would wipe the stock region's audio script); keeping the S66's audio sectors out
  (no reader left, 256 KiB of apps area lost); a B apps run after the body (it would share
  partitions with the body, flasher only, and the owner gave the range to /data).

## D115. The store: page records with commit words, every relocation kept

*2026-12-18, fw89-packages (D111 step 4).* `lib/appstore` (POSIX, host-tested under qemu-arm
and ASan, `test/host/tools/test_appstore.py`).

- A record starts on a 4 KiB page. Its first 1 KiB is a control region holding only the state
  words, each alone in a 16-byte 'A' half: the commit word at +0 and the dead word at +32. The
  header (`FW89APP3` since D133) is at +1024 and the body follows it; header and body are programmed once,
  one call per 4 KiB page from the page's first byte, then read back and checked (CRC), then
  committed; a later write of the dead word retires it. This keeps the EL71's 1 KiB program
  regions (doc/hw/nor-flash.md fact 16) by construction: the control region stays in control
  mode, every other region gets one buffered program from its first byte. The host harness
  refuses any program the chip would refuse. (*History,* owner, 2026-12-18: the first layout,
  `FW89APP1`, with the commit and dead words at +256/+260 in the header's region and the body at
  +512, installed through the flasher but every write on the phone failed with "programming
  region violation", so no uninstall worked on the EL71.) The S75, S68 and SGOLD chips (PRI 1.3) have
  no program regions (fact 19). A record without its commit word is free space after the next erase.
  The newest committed sequence number of a name wins. The host tests cut the power at every
  program and erase of installs, uninstalls, relinks and compactions.
- A record keeps what it needs to be moved (compaction) or relinked without the .elf: since
  D133 the streams of the relocations a move or relink can change (first every relocation with
  its original addend, `struct srel`). Variables and hot code have fixed virtual addresses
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
  the partition being written); a store job closes the running ones first (2026-12-19, above). Hot code is copied to SDRAM when the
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
- An install or uninstall from the UI is a job on its own thread with a progress dialog (D111's
  amendments "installs never starve the phone" and "the install's progress by time"). A
  `.pkg89`'s bundle is its manifest's name;
  every `.elf` in it is installed, then its `share/` files as one resources record.
- `/app` is a read-only NuttX file system over the store (`fw89_appfs.c`, NuttX patch 0012):
  `/app/bin` (programs and UI apps, flat), `/app/lib`, `/app/packages`, `/app/share/<bundle>/`. The terminal finds
  `/app/bin` programs after its built-in commands. Files shows `/app` as a drive with the free
  space, offers Install on `.elf` and `.pkg89` files and Uninstall in `/app`.
- Apps (menu key 1) lists the installed UI apps; Settings → Apps opens the same app with
  `manage`: every package with its version, kind, sizes (record, code, hot code, variables), state,
  dependencies, whether it is open and whether it is flasher only, and Uninstall. Uninstalling an
  app takes its bundle's libraries nothing else uses; a library in use is refused.
- The store mounts when the UI starts (`fw89_store_start` in the app manager), so the relink
  after a core update happens before any package runs.
- Not chosen: packages allowed to install others (no use yet, and it would need a permission
  prompt D111 rules out).

**FW89's own disk on every SGOLD phone** (*owner, 2026-12-18*): Erase drives makes FW89's disk
on every SGOLD layout, from the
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
synth stays only for a phone whose dump lacks the bank.* *Owner, 2026-12-18: remove the FM synth
entirely; SGOLD images are always built with the Siemens bank;* and *keep the run-time NOR copy
removed; "I want any checks in the phone's flash gone": RAM-boot images bundle the bank, route
and DSP stream too.*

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
  *Amended 2026-12-22:* the CX70 too, after its stock's code and a charger trace were
  compared and the emulator test passed (hw/sgold-s66-charging.md "CX70").
- **The temperature comes from the stock's table, embedded at build time** (`tools/sgold/ntc.py`,
  from `FW89_FULLFLASH_S66`, SHA-256 checked): FW89's image overwrites the stock's copy. A build
  without it fails (D124).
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
- Reading the NTC table from the stock region, as the EL71 once did: the S66's image has no stock
  region that keeps it (and D124 ended such reads).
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
  during it). Since 2026-12-21, MP3 and AAC each retain a timeout count across DSP restarts.
  After two synthesis timeouts without a successful synthesis job for that codec, it stays on
  the ARM until the phone reboots. This allows one recovery attempt while bounding the
  [repeated interruptions to PCM playback](emu-gaps/2026-12-20-dsp-jobs-time-out-on-handset.md).
  The PCM player sets itself up again in the writer's thread: ring empty, route
  closed and opened (the DSP's graph went with the restart), the next blocks prime and start it.
  An output start whose route request timed out on the hung DSP is started again once after the
  restart (audiod's `out_dsp.c`, 2026-12-20). Before that change, the track was paused, and a
  video played on silent.
  A writer that waits a second for a block request pings the DSP (`dsp_check()`), which marks and
  restarts a hung one, so playback that sends no commands is noticed too. MP3's direct output
  answers -EIO (its FIFO is gone) and audiod goes on through the ring from the same position;
  MIDI answers -EIO and audiod's track pauses (its waves would have to be downloaded again).
- **Layer 1** shares the DSP: `dsp_on_restart(fn, ctx)` (`platform/dsp.h`, one subscriber) calls
  `fn(ctx, DSP_EVENT_HUNG, why)` at the hang from any context (also the frame interrupt: a note
  only), `DSP_EVENT_RESTARTED` after the boot in the thread that made it with no DSP lock held, and
  `DSP_EVENT_DEAD` when it failed. services/telephony subscribes, and its status thread restarts
  layer 1 as `fw89 radio off` and `on` do (`l1_radio()`), from FW89's side: SieGSM is unchanged.
  Layer 1 sends its setup (decoders, modulator, scaling) again and camps again. A call it
  carried drops. The stop first attempts a network detach for up to 3 s, as on GSM off.
  The log shows `telephony: dsp <hung|restarted> (<why>), layer 1 restarts` and
  `telephony: layer 1 restarted after the DSP's: off <err> on <err>`.
- **PCM during the layer 1 restart** (2026-12-20). The new track may already be playing
  when the radio worker sends IDLE on shutdown and twice during setup. The SieGSM port sends
  its thread commands through `dsp_l1_command()`. For IDLE on pipe 0 the PCM lock covers
  closing the route, sending IDLE, reopening the route and handing the shared block back
  to the player. The ring and direct FIFO stay in place. If the DSP restarted in the
  meantime the writer handles it as above. Frame interrupts never take this lock.
- **Tests:** test/host/platform/test_dsp.c runs the manager, PCM, FLAC, MP3 and FIR over a fake
  DSP (PCM order across accepted and rejected IDLE, a failed route resume, the three hang
  detections, the PW_DOWN and wake-up cases, no false hang with answers in between, the
  restart by reset and records, the latch cleared, a boot that fails). `fw89 dsp-hang` (debug images) writes `dint; brr P:00C6` over the idle loop's first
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
- The switch-off and the restart wait up to 6 s for `powerd-io`, then write the system log and
  sync at powerd's priority: the phone is going off, and nothing should hold up the sync. (2 s until
  2026-12-23: the owner's S75 lost the queue twice behind a flash block's reclaim.)
- **Reclaims while idle (2026-12-23).** On the owner's nearly full S75 `/data` about every 18th
  small save moved 100 KB and erased a block, 1.5-1.8 s with the volume locked: keys waited for
  it. When the screen goes off and nothing plays, `powerd-io` calls `platform_volume_tidy()`
  (sieffs_gc_ahead(), patch 0014) until 64 KiB can be written without a reclaim, one block at a
  time, stopping when the screen comes on. On a copy of that volume no save of 600 waited any
  more, and it took half the erases. A volume with little to reclaim can take up to twice as many.
- While a USB host holds `/data` (-EBUSY) queued lines and settings stay queued and are tried again
  every 5 s, and once more at the switch-off.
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
- **`AT+IPR` as on the stock**, with the speed list of D129 (the same on both families), without
  any speed whose divider error at FW89's clock is over 1 %. The answer goes out at the old speed, and the port switches once it has
  drained (40 ms). `AT+IPR?` reports the speed, 0 for the start speed. `ATZ` and `AT&F` keep it.
- **The BFB speed frame** (BFB mode exists only on FW89: on the stock `AT^SBFB=1` is BFC) is
  accepted for the same speeds. node-sie-serial's codes 230000 and 460000 ask for 230400 and
  460800. The acknowledgement repeats the request, which is the form node-sie-serial checks.
- **Back to 115200** whenever the stock goes back to autobauding: on the `+++` escape, on
  `AT^SQWE=0` from mode 2, on a cable change (`^SQWE: 2` as on the stock; the SGOLD2 images poll
  the accessory lines every 0.5 s during data sessions or while away from 115200), on a restart, on `AT+IPR=0`, and on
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

**The AFC sub-range** (*owner, the same day: "implement everything on the E71 … the AFC
sub-range, as the stock does it."*) follows the stock's output 2 (facts 25–28): the AFC
correction takes the (sub-range − calibrated) × step offset, and the camp's watch moves the
sub-range one step when the AFCVAL's mean settles outside EELITE 307's window. The next radio
start takes a move (R7 and the offset together, `l1hw_rf_subrange_set()`). Every radio start
logs the chip and why (`telephony: rf …`), and the sub-range has its own lines (`telephony: l1
subrange …`).

**Saving the move: an exception to "EEFULL is never written"** (*owner, 2026-12-18, "Yes
implement writing into EEFULL"*). A move is saved into **EEFULL block 5436 at +0x12** as the
stock saves it, so the phone's next start takes it too. (*History:* at first the move lived in
RAM only and was lost at power-off.) Only that field of that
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

**Amended 2026-12-19 (the E71 that never camps, task e71-rx).** The owner's user's E71 found the
FCCH on every try with a steady frequency word near −990, which FW89 refused (|f| > 0x167) without
moving the AFC, so it never reached the SCH; an EL71 showed the same on ARFCN 1018 (f ≈ 410). In
the emulator every telegram, gain, timing and DSP command of FW89's search equals the stock E71's
(doc/hw/gsm-l1-rf-bright6pla.md fact 29). The difference is the stock's: it gives the FCCH's
frequency to its AFC and searches again (fact 30). FW89 now adds a found FCCH's frequency word to
the AFC's correction when it refuses the result, writes the AFCVAL and tries again, for the rest
of that search (at most ±4000 in all; the next search starts from the model again), on every
chip (fact 31). The stock's gain and its tracking after the camp are not FW89's (fact 30): only
hardware gives the word's unit and sign, so `fw89 telephony afc OFFSET` (debug) and the search
lines' `afc=` are the hardware test (doc/hw/gsm-l1-rf-bright6pla.md, "Hardware test"). This also
amends D38's "no AFC tracking after the FCCH": within a search, yes; camped, still no.
*Superseded the same day by [D137](#d137-the-afc-loop-is-the-stocks-in-the-search-and-the-idle-camp):
the move is the stock's update and FW89 tracks while camped.*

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

**Also decided (owner, 2026-12-18):**
- **No packages on the card.** Kits put no copies in /card/fw89/packages, and the phone doesn't
  install from there. Opening a moved app that isn't installed says "Not installed";
  the store app (doc/store-plan.md) is to offer it later.
- **Erase drives keeps installed packages** on every board (below).
- **Relinking stays as it is** (a background job with the "Updating apps" dialog). No fixed
  export table.

**Borderline items (owner, "all as recommended"):**
- JPEG and PNG decoding stay in the core (wallpapers, contact pictures, Java). The Pictures app
  moves.
- Mbed TLS moves with the browser. Nothing in the core needs it: GPRS and OBEX don't, and the
  debug-only test HTTPS server (services/init/src/httpd_tls.c) has stubs in release images. Java
  carries its own copy (MessageDigest) since it moved (below).
- The SSH server (dropbear with libcrypto) stays in the core, in release and debug images.
- The core keeps MIDI, MP3, AMR-NB, AAC and Helix for ringtones and alerts (Helix by the
  owner's amendment the same day). Vorbis, Opus and AMR-WB move.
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
  - A package that is not installed: an error says "Not installed".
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

Now that the EL71/E71 image fits, flash map 3 applies in full there: 0x800000–0xF80000 and
0x1000000–0x1800000 are both writable. On the S66 the piece from 0x1600000 shares its partition
and is flasher only (6144 KiB free with the area empty). The free area with the default
packages since D133 is in D133's table.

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
  *Owner, 2026-12-19: "remove ui.hello and the toolkit demo apps, they are no longer needed".*
  Both apps are gone (fw89-drop-demos); the tests that drove them use Developer, Cell monitor and
  Messages instead (test/ui/shell.walk, test/emu/idle-apps.walk).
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
- The only write is EEFULL 5436 +0x12 (D130 amended); since 2026-12-19 also 5439 +0x34, 16 bytes
  (D137, third amendment).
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

**Amended 2026-12-19, task s75-eefull** (owner: "Do not refuse write on S75, study layout and
also implement it"): **the two writes are allowed in the S75's SG layout too.** The stock S75v40
writes EEFULL blocks as the NSG phones do, a new copy and the old one obsoleted, but with whole
state words and the packed data in 64-byte pieces (doc/hw/eefull-write.md facts 14–18); the
library's SG writer now gives the stock's programs exactly (sieeeprom `doc/format.md` W3: the 15
records of a stock trace, 178 programs, byte for byte). `eefull_write()` takes the SG layout with
the same checks as the NSG path; the EEPROM window has three ranges there (the data, the entry and
the old state word, HAL_CFI_EEPROM_RANGES 3). On the S75 only 5439 +0x34 is ever written: it has
no 5436. **The S66** has the same layout but writes a record's version byte first (fact 19), has
no 5439, a different 5436, and no telephony: FW89 writes nothing there, and
`l1hw_cal_eefull_write()` now refuses a block that isn't 5436 version 1 of 20 bytes or 5439
version 1 of 0x5C bytes. Still never a reclaim or a repair; BCORE and EELITE never written.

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

Amended by D138 (2026-12-19): the buffer is not planar. The CIF writes the stock's format 2, 4:2:0 multiplexed by row pairs, and FW89 decodes it in software, full range, Cr first only for the OV9655. Stills no longer share the preview's buffer: each size has a buffer of its own while it is taken, and photos are JPEG at the size chosen in Settings. The driver moved to `third_party/siecamera`.

Amended 2026-12-19 (the owner, with D138's amendment of that date): format 2 carries 8 Cb and 8 Cr per 16 pixels, not alternating 16-byte planes; the stripes of the first 1280 × 1024 stills came from reading it the other way. JPEG stills have Exif.

## D136. Flash map 5: no stock or crashlog region, one apps run per phone (amends D101, D111, D114, D124)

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

## D137. The AFC loop is the stock's, in the search and the idle camp

*2026-12-19, task afc-track; owner: "get the real one from stock" and tracking while camped "yes"
(decisions 1 and 2 of 2026-12-19). Amends D130's e71-rx amendment and D38. Not yet on hardware.*

- **What the stock does** (doc/hw/gsm-l1-rf.md facts 36–44, the same code and tables in EL71v45,
  E71v45 and S75v40): every found FCCH's word (with its SCH; refused ones too) and, camped, each
  received block's DSP word 0x90 (clamped to ±2000) are summed; an update takes their mean x and
  moves the correction by (x × 64 × g1 + integral) / D, D = 64 × (band MHz / 26), with the gains
  of a schedule per state (the search's 48 → 32, no integral; the idle camp's 36 → 16 with an
  integral). The word is therefore the carrier's error in Hz with a positive sign, by the stock's
  scaling. Each search starts again from the start value.
- **FW89** (siegsm `platform/gsm-l1/l1_afc_track.c`, `l1_afc.c`; fact 45) runs that loop on every
  chip: the search's state 0x0B for each found FCCH (refused before the SCH as before, or accepted
  with its SCH), then the idle camp's state 0x0D with an update every paging period (BS_PA_MFRMS
  from SI3, else 2) over the serving cell's blocks. A dedicated or the packet channel holds the
  AFC; back in the idle camp the loop starts its schedule over. The e71-rx move (the word itself,
  ±4000 at most) is gone; `fw89 telephony afc OFFSET` stays for the hardware test.
- **Not followed:** the stock's states for dedicated and packet channels (0x0E, 0x10, 0x11: their
  mapping to FW89's channels is not traced), the fast step of state 0x0F, the drift predictor
  (used only without a measurement), the start value's slow learning (FW89 evaluates the model for
  each search) and the stock's timer word in the integral's scaling (99 for 102 in the trace).
- **Logs, in every build** (owner: diagnostics without a command): `telephony: l1 afc track camp`
  when a camp starts the loop, `... watch` every 5 minutes camped, `... large` after a measurement
  of 150 Hz or more (at most one line in 10 s), and `... now` in the report: the AFCVAL, the
  correction, how far the loop moved it, the last mean word and the schedule's state. The search
  lines' `afc=` is the loop's AFCVAL after each found FCCH.
- **The Bright's sub-range watch** (D130) now counts one event per update with the loop's
  AFCVAL, as the stock's does.
- Checked: host `test_l1_afc` (the arithmetic against values worked by hand from the stock's,
  the schedule, the word rules, convergence from −990 and 410 Hz and under a drift; with a real
  EL71's fullflash, its log's start 0xD924 and the step to 0xD9A1); emulator `telephony`,
  `gsm-l1`, `gsm-sync`, `afc`, `tx-power` on the EL71, E71 and S75, where the AFC has no effect
  (doc/emu-gaps/2026-12-06-afc-no-effect.md: open loop there, FW89's AFCVAL runs down on its block
  words' bias of a few Hz, the stock's doesn't; gsm-l1-rf.md fact 45). Hardware: doc/hw/gsm-l1-rf-bright6pla.md and
  gsm-l1-rf.md, "Hardware test".
- **Amended 2026-12-19, task afc-dedicated** (owner-approved scope: the dedicated and packet
  states, and FW89's radio timing to match the stock's):
  - *The access and the dedicated channel* follow the stock (gsm-l1-rf.md fact 46): state 0x0E
    from the first access burst until DM_EST, DM_REL or a reset, 0x10 on a dedicated channel, gain
    set 2 (A0CB1548), F − 0x33 into them and + 0x33 back, an update every 51 frames, callback 1's
    "no high-quality block, no measurement". Logged as `telephony: l1 afc track access …` and
    `… dedicated …`. Still not followed: the packet channel (0x11, held as before), 0x0F's fast
    step, the drift predictor, R+4's timer ratio, and the start value's learning, which writes
    EEFULL 5439 and waits for the owner's decision.
  - *Downlink timing tracking* (gsm-l1.md fact 26): the idle camp moves the frame by the mean
    timing word every update, through CORRECTION, as the stock's FUN_a0a78b9c → FUN_a0984810 →
    A098489C does (the deep-sleep work's correction path). The dedicated channels' variant (fact
    27) is not followed.
  - *The uplink window* is the stock's template per phone (gsm-l1.md fact 28) and the timing
    advance an ADVANCE event of −8 ticks a step (fact 29: FW89's had the wrong sign).
  - *The access burst's random bits* come from NuttX's getrandom() (`os/nuttx/siegsm/config.h`
    HAVE_GLIBC_GETRANDOM): without it libosmocore's osmo_get_rand_id() returned success over
    uninitialised bytes, and a real EL71 sent `ra 01` on all 24 attempts.
  - *L1CTL's frequency error* is Hz (OsmocomBB's ANGLE_TO_FREQ); the ×10 in `src/l1.c` and the
    SDK's /10 are gone (gsm-l1-rf.md fact 24).
- **Amended again 2026-12-19, task afc-dedicated, second round** (owner, through the coordinator:
  "1. Yes" to the start value's learning with its EEFULL 5439 +0x34 write, and "Yes" to the packet
  state, 0x0F's fast step, the drift predictor, R+4's timer and the timing variant):
  - *Done:* the start value is the stock's A8F1D658, moved only by the learning's RAM moves
    (1/16 toward the model before a search past 40, a quarter toward 30 camp corrections, 1/16 in
    0x0F–0x11), searches start from it, and the idle camp's K is the stock's frames to the next
    paging read (51 n − 3). gsm-l1-rf.md fact 47.
  - *Approved but not implemented*, each blocked by stock inputs not yet identified (fact 47
    lists them): the learning's sums and their EEFULL write (six of the sample's conditions; the
    stock discards the fit, so the write never changes its start value), the drift predictor,
    0x0F (its L1 primitive), the packet state 0x11 and the timing variant's modes. The EEFULL
    write would be a further exception to D130/D132, recorded with it when it is implemented;
    until then 5436 +0x12 stays the only write.
- **Amended a third time 2026-12-19, task afc-dedicated** (owner: "1. Yes", the learning with its
  write): *the learning's sums are the stock's and are written back*, gsm-l1-rf.md facts 48–50.
  This is **a second exception to D130 and D132's "only 5436 +0x12"**: **EEFULL 5439 +0x34, 16
  bytes** (the sample count and the four sums), written as the stock's FUN_a0b218ce writes them
  (the 16 bytes into the stored block, the rest as stored) after each sample, through sieeeprom
  with D132's write (a new copy, the stock's order, never a reclaim or repair), from layer 1's
  thread. Around it: the stored block must be version 1 and 0x5C bytes, every other byte as
  layer 1 loaded it and the 16 as it last wrote them, and it is read back after; on any
  mismatch nothing (more) is written and the failure is logged. BCORE and EELITE are never
  written. (The S75's SG layout was refused at first, its sums kept in RAM; since D132's amendment
  of 2026-12-19 the S75 writes them too.) The receive-gain inputs (A8F1E764, A8F1E760) are mapped onto FW89's camp in fact 50; the stock
  discards its fit, so the write never changes the start value, on either firmware.
  - *The drift predictor* is the stock's too (fact 51): its index is the uplink's lowest power
    control level (A8F1D6C6), its sign the state's class (S+0x50, negative in the channels' class).
    It runs in 0x0D, 0x0F and 0x11 and stands in for the integral without a measurement; in the
    states FW89 runs it changes nothing yet.
  - *Still not followed:* 0x0F with its fast step and the dedicated/packet timing variant. The
    stock starts them from per-channel frame schedules, not from one L1 primitive (fact 52): 0x0F
    with timing mode (1, 1) in seven schedules, 0x10 with (9, 2) in the SDCCH's. Which channels
    the seven start was not established, so FW89 keeps 0x10 for every dedicated channel. The
    packet state 0x11 (callback A0BB3E52, the packet categories) was not reached in this round
    and stays held.
- **Amended a fourth time 2026-12-19, task s75-eefull** (owner: "Yes, match stock for GSM"):
  *the idle camp's monitors are the stock's rounds* (gsm-l1.md fact 30). Each round of 204 frames
  measures up to six BA carriers once each, three a free frame, continuing the list's rotation, and
  then the serving cell in every later monitor slot, the round's last neighbour frame's spare
  slots too. The serving cell's monitor feeds RXLEV and the learning's level variability as
  before (fact 50), now with neighbours as well. Before this, FW89 measured the serving cell only
  without neighbours. *An access answered with a packet channel ends there*: the AFC state goes
  back to the idle camp's 0x0D when the packet channel starts, as an access answered with a
  dedicated channel ends at its DM_EST. Before, it stayed 0x0E after a GPRS attach until the next
  DM_EST or release. In the emulator that held level_var at 900 and kept bit 7 clear: that was the
  cause of fact 50's "no sample yet", since the built-in cell has no neighbours
  (emu-gaps/2026-12-19-builtin-cell-no-neighbours.md). A test hook, `fw89 telephony afc learn`
  (`gsm_l1_afc_learn()`), takes one sample at the next idle update without the hold-off and
  conditions and writes it as every sample is written. The S75 emulator test uses it, because
  the hold-off after the location update's SDCCH alone (0x2F9D, about 2000 updates) takes 16
  minutes.

## D138. The camera driver is siecamera; stills are JPEG at the stock's sizes (amends D135)

The EL71/E71 CIF and sensor code moved from hal/src/camera to `third_party/siecamera`, an MIT library of FW89's own with its own history, tests and the raw-frame renderer, like sieeeprom (D130). It drives the hardware through a port the HAL supplies (hal/src/camera/camera_port.c: registers, pins, supply, CLKOUT2, the camera I²C pair, cache, time, log) and holds no stock data: the sensors' startup tables are still extracted at build time from the owner's fullflash (tools/re/stock_camera.py), now with their table numbers for the log. platform/camera keeps the session (shared by the Camera app and the debug commands, serialised by a mutex), and the SDK adds `fw89_camera_size`, `fw89_camera_still`, `fw89_camera_abort` and `fw89_camera_dump`.

**Format.** The handset's frames show the CIF's format 2 is 4:2:0 multiplexed by row pairs: a luma row, then luma and chroma in alternating 16-byte bursts, the chroma bursts alternating between the planes ([camera hardware](hw/camera-stock.md), "What the CIF writes"). FW89 programs the same registers as the stock and decodes this layout. The stock's OmniVision tables set full-range output, so the conversion is full-range BT.601 (JFIF). The OV9655 is set to send Cr first; the MT9M111 keeps its default, Cb first. Both need a dump from hardware to confirm.

**Sizes.** Four of the stock's five CamAE sizes, largest first; the default is 1280 × 1024, chosen because the stock's own default was not found and accepted by the owner (2026-12-19):

| Size | CIF | Frame buffer | JPEG work memory |
|---|---|---|---|
| 1280 × 1024 | 1280 × 1024, row 0 | 1966080 bytes | 43448 bytes |
| 640 × 480 | 1280 × 960 (row 1), halved | 1843200 bytes | 28088 bytes |
| 320 × 240 | 320 × 240 (row 2, the CIF scales) | 115200 bytes | 14648 bytes |
| 240 × 320 (wallpaper) | 1280 × 960, halved, then cropped at 200,80 | 1843200 bytes | 18488 bytes |

The stock's 160 × 120 is not offered (the owner, 2026-12-19). The preview stays 320 × 240 in its own 115200-byte buffer for the session. A still's buffer is allocated with hal_dma_alloc for the capture and freed afterwards with the new hal_dma_free (the bare-metal pool keeps it). A CIF that would not stop keeps its buffer for good, as before. The largest still needs about 2 MB of heap while it is taken, the preview another 115 KB.

**JPEG.** The stock encodes in software on the ARM with IJG libjpeg 6b; the CIF has no encoder and no DSP role was found. FW89's tree has only libjpeg-turbo's decoder, so FW89 has its own baseline encoder (in siecamera at first, in `services/encode` since the split below): 4:2:0, the standard's Annex K tables scaled by the IJG quality formula, a fixed-point AAN DCT, written through a callback while it reads the frame 16 rows at a time, with no RGB copy. Settings offers quality Low 60, Normal 80 (default) and High 92. Host tests decode every size with Pillow at 45 to 53 dB against the 4:2:0 reference.

**BMP** is offered on every build (the owner, 2026-12-19): Settings → File format chooses JPEG (the default) or BMP. FW89 writes it (`enc_bmp`, `services/encode`): 24-bit, bottom-up, the header and then two rows at a time from the same frame, so no RGB copy of the picture is made; its work memory is two BGR rows and one row pair's samples, 19200 bytes at 1280 × 1024 (the JPEG's is 43448), beside the frame buffer. A 1280 × 1024 BMP is 3932214 bytes. The Pictures viewer and Files open it like any BMP. Host tests write one at every size and check the header, the length, rows from both ends and the middle, and Pillow's decode.

**Settings.** The Camera's left soft key opens Settings: Resolution, Quality and File format, each a list of choices, kept in the "camera" namespace (`/data/fw89var/settings/app-camera`).

**Close.** Leaving the Camera aborts the frame in progress (`fw89_camera_abort`) instead of waiting for it: the handset's 245 ms close was the worker waiting for a dark frame.

**Debug.** `fw89 camera-dump [SIZE]` writes one raw frame with the CIF's and the sensor's registers (siecamera's SCAMRAW1) to /card/fw89var/camera, and `fw89 camera-bench` times every size's encode from a synthetic frame. siecamera's `tools/siecamera_raw.py` renders a dump, a raw file or an old FW89 BMP under every plausible format.

*Amended 2026-12-19 (the owner: "siecamera should be limited to the driver, the codecs should be in fw89"):* siecamera keeps the CIF and sensor sessions, the geometry, the format-2 layout and its de-interleave into planar row pairs (`siecamera_image_pair`), the BGR preview rows and the raw dumps. The JPEG and BMP writers, the video encoders and the MP4 writer are FW89's, in `services/encode` (a library compiled as ARM code; a services library rather than lib/ because it also compiles minih264e, third-party code). The platform no longer encodes: `camera_picture` captures and lends the picture to a callback as row pairs, and the SDK's `fw89_camera_still` encodes it.

*Amended 2026-12-19 (the owner: "Camera images look better but still have stripes now ... Also add EXIF to JPG"; "make sure we're using the registers from the latest pmb887x-dev bsp"):*

- **Format, corrected.** Each 16-byte chroma burst is not one plane: per 16 pixels of a pair's second row the CIF writes 16 luma, then 8 Cb and 8 Cr. Reading a burst as 16 samples of one plane put Cb and Cr side by side in 16-column blocks, the green and magenta stripes of the 1280 × 1024 stills. The owner's pictures and the bsp's own CIF probes (`MBL420`, commit `dcbb44a`) agree ([camera hardware](hw/camera-stock.md), "What the CIF writes"). The MT9M111 sends Cb first (confirmed from the stills). siecamera's `siecamera_frame_pair` reads the corrected layout; the register values were right and are unchanged. siecamera names the CIF's registers as the bsp does (`src/cif_regs.h`), and the bsp submodule is at `dcbb44a`.
- **Exif.** JPEG stills carry an APP1 Exif segment right after SOI, before the JFIF APP0 (Exif readers find it first; JFIF readers still find APP0): Make "Siemens", Model (the phone, "EL71"), Software "FW89 <version> <commit>", Orientation 1, 72 dpi, YCbCrPositioning centred, DateTime, DateTimeOriginal and DateTimeDigitized from the clock in the phone's time zone with OffsetTime, OffsetTimeOriginal and OffsetTimeDigitized from the time-zone setting, ExifVersion 0232, ComponentsConfiguration, FlashpixVersion, ColorSpace sRGB, PixelX/YDimension. The dates are left out while the clock is before 2001 (never set). No exposure, ISO, aperture or focal length (FW89 doesn't know them for these sensors), no GPS, no thumbnail. FW89's own writer (`services/encode/src/exif.c`, `enc_exif`, `enc_jpeg_exif`; `enc_jpeg` is unchanged and writes none) builds about 420 bytes in the encoder's output buffer, so no extra memory, in 90 µs on the emulated EL71 (`fw89 camera-bench still`; about 0.3-0.4 ms on the phone), against 180 ms for the smallest still's JPEG. BMPs carry no metadata.

*Amended 2026-12-20 (the camera tests on the emulator's CIF and OV9650, emulator `dd0ab6e4fe`; the EL71 with `siemens-el71+ov9650`, doc/emu-gaps/2026-12-20-el71-no-camera-sensor.md):* `test/emu/camera_photo_test.py` takes a photo at every size, quality and format through the Camera's keys, EL71 and E71, and compares each with what the sensor saw (test/emu/camera_input.py's shapes): size, no shift, Y PSNR 35/39/45 dB for JPEG Low/Normal/High and 50 dB for BMP (measured 38.5/42.1/48.1/53.1 at worst), SSIM, the colour of flat areas, larger files at higher quality, and the Exif (Make, Model, Software, Orientation, the pixel dimensions, the date; exiftool's validation). The 320 × 240 reference is every 4th sample of the 1280 × 960 window: the emulator's CIF reduces without a filter, the handset's may not. `test/emu/camera.walk` shows the real viewfinder and the saved photos against goldens. The Camera app logs `camera: viewfinder ready` and `camera: saved PATH` when the screen shows them, for the walks. Stills: 1280 × 1024 takes about 200 ms to capture and 1.0 s (JPEG) to 2.3 s (BMP) to encode and write in the emulator; the owner's handset took 130 ms and 2.2 s. The S75's camera (behind the W2182) and the MT9M111 are not modelled (doc/emu-gaps/2026-12-20-s75-no-camera.md, 2026-12-20-no-mt9m111.md); the S68 has no camera.

## D139. Optional predictive input for prose

FW89 uses the MIT editor and lookup logic from 7cmOS with independently licensed
English and Russian lists (see `assets/t9/PROVENANCE`). No proprietary T9 engine or
phone dictionary is used. The SMS body opts in through `fw89_prose_push`. Prediction
starts off. The ordinary editor, including file names, URLs and numbers, keeps its
existing behaviour. See [the controls](ui/README.md#predictive-text-t9).

**Language packages.** Flash builds install English (`t9en`) and Russian (`t9ru`)
by default. Each package exports its own versioned dictionary. Store pins keep the
data mapped while installed. A mutex protects lookups while the store replaces or
removes a dictionary. The editor falls back to multi-tap for a missing language.
Personal history is independent of both packages. RAM builds without an app
partition link the same compressed tables directly. The S66 shell and 8 MiB S66
RAM build have no Messages and retain multi-tap alone.

**Space and latency.** The offline generator groups words by their first four
keys. For those keys the index already identifies the key, so a letter needs only
2 or 3 bits for its position on that key. Later letters use 5 bits in English and
6 in Russian. Russian stems use a 10-bit index into shared sets of endings.
The editor reads matching buckets in flash and expands candidates into UTF-8
without unpacking a whole dictionary into RAM. The two ARM modules occupy
717,496 bytes combined, down from 1,960,810 bytes of tables before packing.
These figures exclude package metadata, license notices and flash alignment.

**Personal data.** Learning and next-word suggestions have independent switches.
Only whole words typed and confirmed in a predictive editor can be learned. The
editor never scans existing messages. Confirming a word can teach the dictionary
even if the message is later discarded. Clearing history removes words and pairs.
Disabling learning leaves the dictionary intact.

The UI thread keeps up to 128 personal words and 128 pairs in a lazily allocated
cache. This bounds memory without adding SQLite to the firmware. Rank by frequency
then recency, preferring exact words to prefixes. Evict the oldest automatic entry
first and keep manual additions. Save occupied entries to `FW89_VAR_SETTINGS/t9-v1`
through safefile (D28) on editor close and after manual changes. A power loss during
editing can lose the latest learning. Prediction works without writable history storage.

**Keys as the stock's (the owner, 2026-12-19).** "For shortcuts in T9 change them to match
siemens stock. Left soft key to change word. # to switch between enabled/disable." The left
softkey shows the next candidate (labelled *Next* while there are others; *Spell* when the keys
have one word, *Save* after spelling, as the stock's); `#` turns T9 on and off and sets the same
switch as Settings and Options, so later editors start that way; hold `#` lists the input modes,
as the stock's does, and is where a prose editor changes case. The rest follows the stock x75
editor where it is known (doc/ui/stock-t9.md): `1` space, Clear one key back, Right ends the
word, the pill `T9Abc`. Where the stock is not known or FW89 already differs (hold `*`, Send for
Options, hold `1` to spell), FW89's keys stay. Where the stock and the owner's rules differ, the
owner's win: the stock's short `#` cycles the case and T9 modes together.

*Owner notes, 2026-12-19.* (1) Case change through hold `#` and its list: "Yes, as long as it
matches stock". The list is now the stock guide's input variants in the order its short `#`
steps through them, `abc`, `Abc`, `T9abc`, `T9Abc`, `123`, labelled as the pill shows them;
choosing a T9 variant turns T9 on (and keeps it, as `#` does), a plain one turns it off, `123`
leaves it. `ABC` left the list, as the stock has none; plain fields' multi-tap `#` keeps it.
What the stock selects when the list opens is not known; FW89 selects the current variant
(doc/ui/stock-t9.md). (2) The left softkey cycling the next-word suggestions: "Yes, cycle"
(kept). (3) The Options T9 item setting the persistent switch: "Yes" (kept).

## D140. Video recording: MPEG-4 Part 2 and AAC-LC in fragmented MP4

*Owner, 2026-12-19:* "Implement video recording too, analyze what stock does. And let's pick the best format"; "For container format use mp4 if feasible"; "Preferably do not use AMR for audio, it's low quality"; "uncompressed audio is not acceptable either". The stock's recorder ([camera hardware](hw/camera-stock.md), "Video recording") writes 3GP with H.263 at 176 × 144 and 15 frames/s and AMR-NB at 8 kHz, about 143 kbit/s together, through CamAE and the object server.

- **Container: MP4 (ISO BMFF), fragmented.** `enc_mp4` (`services/encode`; first written as `siecamera_mp4`) writes `ftyp` (`iso5`, compatible `iso6`, `mp41`) and a `moov` with empty sample tables and `mvex` at the start, then a `moof` + `mdat` per fragment. Each fragment starts at a key frame, one a second, and holds at most 64 samples a track; the writer keeps one fragment in RAM (the caller's buffer, 256 KB in the tests) and writes it whole. A recording cut by a power cut or a full card keeps every complete fragment: the host test cuts a 4-second file at 60 % and FFmpeg still decodes 38 of its 60 frames. Fragmented MP4 is what browsers, Android's and Apple's players and FFmpeg (FW89's player, D77) read; nothing has to be rewritten at the end, so stopping is instant and needs no second pass over the card.
- **Video: MPEG-4 Part 2 Simple Profile** (`mp4v`, object type 0x20), I-VOPs once a second and P-VOPs with skipped macroblocks and small motion between them. Compared:
  - *MJPEG in MP4* reuses FW89's JPEG encoder (`enc_jpeg`, then in siecamera) unchanged, but every frame is a key frame (about 5 to 10 times the bits of MPEG-4 P frames at the same quality on a still scene, so the card's write rate and space, not the CPU, limit it), and MP4 players outside FFmpeg mostly refuse MJPEG (`jpeg`/`mjpa` sample entries are QuickTime's; Android's and the browsers' players do not decode it).
  - *H.263 baseline* (the stock's) allows only the fixed sizes (128 × 96, 176 × 144, 352 × 288 …), not the camera's 320 × 240, and is MPEG-4 Part 2's short-header subset anyway.
  - *MPEG-4 Part 2 SP* has the same 8 × 8 DCT, quantiser and zig-zag as the JPEG path (the costly part of an I frame costs the same as the JPEG of that size), takes any size in multiples of 16, and plays in FW89's player, VLC/FFmpeg, Windows' Media Foundation, macOS/iOS and Android's software decoder.
  - *H.264* needs an encoder an order of magnitude heavier (CABAC/CAVLC, intra prediction, 4 × 4 transforms, deblocking) for the ARM926 at 208 MHz, and the permissive encoders (OpenH264 is BSD but needs ARMv7 NEON for speed) do not fit.
  The encoder was FW89's own (MIT, written from ISO/IEC 14496-2's tables), in siecamera, then in `services/encode` when siecamera became driver-only (D138); since the amendment "faster encoder" below it is PacketVideo's (Apache-2.0) behind the same `enc_m4v` calls.
  Measured (`fw89 camera-bench`, debug EL71 image in the emulator, phone's clock, 2026-12-19): a 320 × 240 frame costs 80 ms and 26456 bytes as a q80 JPEG (the format-2 read, 4:2:0 DCT, quantiser and Huffman coding), 20 ms as BGR rows; 640 × 480 370 ms, 1280 × 1024 1280 ms. So MJPEG at 320 × 240 stops at about 12 frames/s on the CPU alone and needs about 3.2 Mbit/s at 15 frames/s. An MPEG-4 I-VOP costs about what the JPEG does (same transform and quantiser; its VLCs are table look-ups like Huffman's), once a second; a P-VOP codes only the macroblocks that changed (a sum of absolute differences per macroblock decides), so a still scene costs a fraction of that and a moving one up to an I-VOP's. That fits 15 frames/s at 320 × 240 with sound when much of the picture is still, and degrades to fewer frames (MP4 keeps each frame's own duration), never to a broken file. These are emulator times: the handset's need checking with the same command.
  Measured with the encoders (`test/emu/camera_bench_test.py`, debug EL71 image, the emulator's memory timing, 2026-12-19; the JPEG line reads 110 ms there): FW89's first MPEG-4 encoder at 320 × 240 costs 190–250 ms an I-VOP, 67–89 ms a P-VOP over a still scene with a moving object and 167–176 ms a P-VOP when the whole picture pans 3 pels a frame (qp 6–12; P-VOPs 190–1830 bytes, I-VOPs 6–13 KB; 246 KB of work memory). vo-aacenc costs 3 % of the CPU at 8 kHz mono, 16 kbit/s and 7 % at 16 kHz, 24 kbit/s, so AAC-LC stays and IMA-ADPCM is not needed. A 15-frame GOP is then 1.3 s (still scene) to 2.7 s (panning) of encoding: 15 frames/s at 320 × 240 is not reachable in the emulator; about 10 frames/s over a mostly still scene and 5 when panning are. -O2 made the JPEG slower (160 ms) and the MPEG-4 encoder no faster, so the encoders stay at the image's -Os.
- **Size and rate** (superseded: 176 × 144 is the default and the rate adapts, see the amendments below)**:** 320 × 240 at 15 frames/s, the stock's rate, from the CIF's format 2 path that FW89 already decodes (the 320 × 240 row, 115200-byte frames). The stock's own recording row (176 × 144, format 4) is not used: format 4's layout is unknown and can't be captured in the emulator (doc/emu-gaps/README.md, "Fixed upstream"); `fw89 camera-dump` will offer a raw format-4 dump so the owner can capture one. Settings offers the size (320 × 240 default, 176 × 144 cropped and scaled from it) and quality (the quantiser).
- **Sound: AAC-LC, mono, 16 kHz, 32 kbit/s** (`mp4a`, object type 0x40), encoded on the ARM with VisualOn's fixed-point encoder (`vo-aacenc`, Apache-2.0, as in Android). AMR-NB is what the stock uses but is speech-band (8 kHz, 12.2 kbit/s at most); PCM is uncompressed; IMA-ADPCM has no MP4 sample entry that players outside FFmpeg accept. AAC-LC plays everywhere MP4 does, and FW89's player hands it to audiod's decoder (D106). Its cost on the ARM926 is not measured yet: it is measured together with the video encoder at 15 frames/s once vo-aacenc is vendored; if it cannot keep up, IMA-ADPCM in MP4 is the fallback, at the price of playback outside FFmpeg (most MP4 players reject it). The stock offers no AAC or MP3 encoding to reuse: its recorder's conversions take only `audio/amr` as sound (`A0FEC6D0`), the image's AAC strings are PacketVideo's decoder's (`x-pvmf/audio/aac`, `A00B03D0`), and no AAC or MP3 encoder string was found in the ARM image (the DSP streams themselves were not disassembled). FW89 has no microphone capture path yet: until audiod gains one (the AFE's uplink ring, which the EL71/E71 emulator now feeds from a WAV, doc/emu-gaps/2026-12-06-microphone-input-silent.md), recordings have no sound track and the "Sound" row is not offered.
- **Where:** `Videos/VID_NNNN.mp4` on the card, `/data/Videos` without one, named like the photos. Recording stops cleanly (the fragment in RAM written, then the file closed) when the card has less than 1 MB left, on the low-battery warning, on an incoming call and when the Camera is left.

*Amended 2026-12-19 (codec comparison).* The owner: "Let's look at faster modern formats, that are not too big either", "Keep in mind real arm is 3-4 times slower than emulator", "I'll also consider less permissive licenses for good results", and "Accept 8 kHz for now". Measured with `fw89 camera-bench video176 video320 audio` (`test/emu/camera_bench_test.py --sections`, debug EL71 image, the emulator's memory timing, phone clock; the encoders are ARM code, see below) and on the host (`tmp/`-only harness: a natural photo cropped into a 3-pel-a-frame pan and a still with sensor noise, 45 frames, GOP 15, FFmpeg decoding, Y PSNR). Emulator ms are I-frame / P-frame over a still scene with a moving object / P-frame over a pan; the handset column divides the emulator's frame rate with sound (15-frame GOP, AAC 8 kHz) by 3 to 4.

| Codec (encoder, licence) | ARM code | Work RAM 176×144 / 320×240 | Emulator 176×144 ms | Emulator 320×240 ms | Handset frames/s 176×144 (object / pan) | Natural pan at about 35.5 dB, kbit/s 176×144 / 320×240 | Plays in FW89 / PCs / phones |
|---|---|---|---|---|---|---|---|
| MPEG-4 Part 2 SP (FW89's `enc_m4v`, MIT) | 15 KB with DCT and MP4 writer | 82 / 238 KB | 50 / 20 / 48 | 160 / 64 / 121 | 10.5–13.9 / 4.7–6.3 | 46 (qp 8) / 130 (qp 6) | yes (FFmpeg `mpeg4`) / yes / yes |
| H.264 Constrained Baseline (minih264e, CC0), speed 10 | 37 KB | 153 / 432 KB | 90 / 75 / 80 | 290 / 218 (Thumb) / 241 | 3.0–4.0 / 2.8–3.8 | 15–19 (qp 30–34) / 45 (qp 30) | yes (`h264`) / yes / yes |
| H.264, minih264e speed 5 (quarter-pel, deblocking) | 37 KB | as above | 120 / 145 / 146 | 330 / 414 / 448 | 1.6–2.1 | about 5 % smaller than speed 10 | as above |
| H.263 baseline (stock's; FFmpeg `h263`, LGPL, host only) | not built | — | as MPEG-4 (same core) | not allowed (fixed sizes) | as MPEG-4 | 45 (q 8) | yes / yes / mostly (3GP) |
| MJPEG in MP4 (FW89's `enc_jpeg`) | 6 KB | about 10 / 13 KB | about 50 every frame (JPEG 320×240: 140 Thumb) | 140 (Thumb) | about 5–7 | 238 at 30.9 dB (q 8) / 617 | FFmpeg only; Android's and browsers' players refuse it |
| x264 ultrafast baseline (GPL-2.0+), host C proxy | about 1 MB, no ARMv5 assembly | several MB | not built | not built | host C: 0.8× minih264e's time | 15 / 42 (crf 32) | as H.264 |
| FFmpeg `mpeg4` encoder (LGPL-2.1+), host C proxy | about 150 KB more in FFmpeg | — | not built | not built | host C: 1.1× minih264e's time | 35 / 97 (q 8) | as MPEG-4 |

Host CPU time without SIMD for the 450-frame 320×240 pan (a proxy only; the ARM926 runs Thumb or ARM without SIMD): x264 ultrafast 0.73 s, FFmpeg MJPEG 0.77 s, minih264e speed 10 0.90 s (32-bit, plain C), FFmpeg mpeg4 1.0 s. minih264e's own profile: transform and quantisation about a third, SAD about a quarter, mode decision a fifth; no cheap cut. Not viable: **VP8** (libvpx, BSD) has no ARMv5 code, a realtime encoder several times minih264e's work and size, and no standard MP4 sample entry FW89's or phones' MP4 players take; **HEVC** and **AV1** encoders (x265 GPL, kvazaar BSD, libaom/SVT-AV1 BSD) need ten to a hundred times H.264 Baseline's work per pixel (larger transforms, many more modes), far beyond 208 MHz; **OpenH264** (BSD-2) has no ARMv5 assembly and is several hundred KB, its C path no faster than minih264e's. The copyleft encoders are no faster on this hardware in C, so none is proposed. Their consequences, if the owner ever wants one: x264 is GPL-2.0-or-later, which makes the firmware image GPL-3.0 (D30, D66: one image with every feature) and needs the owner's approval like any GPL code (AGENTS.md); FFmpeg's encoders are LGPL-2.1-or-later as its decoders already are (vendored, relinkable per THIRD_PARTY.md); either would be a separate `third_party` component or an installable package (D131), never part of siecamera (MIT) or `services/encode`.

- **Choice: MPEG-4 Part 2 Simple Profile, FW89's own encoder, kept.** H.264 files are 2.5 to 3 times smaller at the same quality, but minih264e costs 1.5 to 4 times more per frame on the ARM926 (no ARMv5 SIMD; its P-frames always transform and quantise), and the handset is the limit: 176 × 144 H.264 reaches 3–4 frames/s there, MPEG-4 Part 2 5–14. Card space is not a constraint at these rates (MPEG-4 at 176 × 144 is about 50 kbit/s with sound, 22 MB an hour). minih264e stays in `services/encode` (`enc_h264`, avc1 tracks in `enc_mp4`, `test/host/encode/check_h264.py`) for the bench and a later "Smaller files" option if the owner wants one (37 KB of code).
- **Encoders as ARM code.** `services/encode` is in `FW89_ARM_CODE` (as the audio codecs and FFmpeg): the MPEG-4 I-frame at 176 × 144 went from 120 to 50 ms and the panning P-frame from 84 to 48 ms (with an exact shortcut: residual blocks whose absolute sum is under 8 qp quantise to zero, so their transform is skipped; output bit-identical), for 14 KB more code.
- **Size and rate (amends "Size and rate" above): 176 × 144 by default**, 320 × 240 offered in Settings. At 176 × 144 the handset should reach about 10 frames/s over a mostly still scene and about 5 when panning, on the encoder alone; 320 × 240 about 3–4 and 2. The recorder asks for 10 frames/s and keeps each frame's real duration in the MP4, so a slower handset gives fewer frames, never a broken file. Key frames once every 2 s (an I-frame costs 2.5 P-frames). MPEG-4 Part 2 has no intra refresh in Simple Profile without resync work, so it is not used. These rates are estimates from the owner's 3–4 factor; `fw89 camera-bench video176` on the handset confirms them.
- **Sound: AAC-LC 8 kHz mono, 16 kbit/s** (the owner, "Accept 8 kHz for now"; amends "Sound" above): the stock recorder's microphone path delivers 160 samples every 20 ms at 8 kHz (doc/hw/dsp-audio-el71.md, facts 56–57). vo-aacenc costs 3–4 % of the emulator's CPU there, so about 10–15 % on the handset.
- **Status.** Accepted and implemented: the container, the encoders and their place (`services/encode`), the codec choice, ARM code. Still proposed (not built): the microphone capture in audiod, the recording pipeline, the Camera app's video mode, `fw89 camera-dump` format 4.

*Amended 2026-12-19 (recording built).* The owner: "Let's support mpeg4 part2": MPEG-4 Part 2 is the recording codec; H.264 stays in `services/encode`, unused by the recorder. Implemented as proposed above, with these details:

- **Microphone.** audiod's capture (doc/audiod.md "Capture"): the stock sound recorder's routing request and the mask ROM's voice memo recorder, whose 8 kHz uplink block FW89 reads from D:3C0E every 20 ms (doc/hw/dsp-audio-el71.md fact 58). Capture has the audio path to itself as a call does: playback stops and is refused meanwhile, and a call ends it. Any client may use it: `AUDIOD_REQ_CAPTURE` and the SDK's `fw89_audio_capture_*` (0.53). In the emulator (`test/emu/mic_test.py`): 500 of 500 blocks in 10 s, micfeed's 1 kHz tone at 1000 Hz.
- **Pipeline.** `enc_rec` (`services/encode`, encoder-agnostic above `enc_m4v`) times and muxes; the SDK's `fw89_camera_record_*` (fw89/system/camera.h) drive it from the Camera's worker thread: a preview frame (the CIF's 320 × 240 format 2), its centre at the recording size lent to the encoder, the sound captured since the last picture through AAC-LC, and `fsync` after each complete fragment, so a power cut keeps everything up to the last fragment. Pictures come at most every 100 ms (10 frames/s; 15 since the owner notes below) and as fast as the phone codes them otherwise: each keeps its own duration (the capture times), so a slow phone records fewer frames, never a late or broken file. The sound is lined up with the pictures by the capture times: it starts `AACENC_DELAY` (1760 samples, the encoder's look-ahead and the decoder's priming, measured with FFmpeg) before the first picture, a lost block is filled with silence and an overlap cut, so it stays within 10 ms of where it belongs; the host test (`test/host/encode/check_rec.py`) finds the sound 18–20 ms before the picture at every event, within a frame. RAM while recording: 176 × 144 about 290 KB, 320 × 240 about 470 KB (the encoder's work, a 128 KB fragment, two coded-picture buffers), the 115 KB preview frame and 3 s of sound (48 KB).
- **Measured** (`test/emu/camera_record_test.py`, the test pattern panning a pel a frame with a moving box, micfeed's tone, debug EL71 image, the emulator's memory timing): 176 × 144 9.1 frames/s with the recorder busy 52 % of the time; 320 × 240 5.1 frames/s, busy 99 %. On the handset (3–4 times slower) about 4–6 frames/s at 176 × 144 and 1–2 at 320 × 240, before the faster MPEG-4 encoder in progress (branch fw89-mpeg4-speed); the recorder needs no change for it. The camera's capture time itself is not in these numbers (the emulator has no CIF, doc/emu-gaps/README.md, "Fixed upstream"); on the handset a preview frame takes a sensor frame period on top.
- **Camera app.** The joystick switches the viewfinder between Photo and Video (the title says which; kept in Settings' namespace for the next start). In Video, the centre or camera key starts and stops a recording; the caption shows a red ● and the time (and "no sound" when the microphone was busy), and Stop replaces Back. Settings → Video size: 176 × 144 (default) or 320 × 240. The preview is refreshed every other picture while recording (every fourth since the owner notes below). Stops, each leaving a complete file and saying why under the preview: below 1 MB free on the recording's volume, at powerd's low-battery level (10 %, not charging), when the card goes, when a call takes the microphone, and when the Camera is left (the incoming call's screen pauses it).
- **Format 4.** `fw89 camera-dump 4` captures the stock's recording row (176 × 144, crop 1252 × 1024 at x 14) raw in the CIF's format 4 (siecamera bd3d875), so the owner can capture one; FW89 still records from format 2.
- **Status.** Implemented and tested in the emulator from the test pattern (`fw89 camera-record`, which FW89's video player plays with sound) and on the host. Only the handset can confirm: the camera path while recording (capture time per frame, the preview's cost), the frame rates, the microphone's level and the AAC delay with the phone's own decoder.

*Amended 2026-12-19 (faster encoder).* The owner: "Let's support mpeg4 part2, but see if there any encoders that can support better FPS". The stock records H.263 at 176 × 144 and 15 frames/s with PacketVideo's M4V/H.263 encoder, running as ARM code with no DSP or hardware help (doc/hw/camera-stock.md, "Video recording"). AOSP publishes that encoder under Apache-2.0. Measured as the table above, plus guest instructions under qemu-arm at -O2 (the bench's scenes, and a natural photo panned 3 pels a frame and held still with sensor noise; FFmpeg decoding, Y PSNR):

| MPEG-4 Part 2 encoder (licence) | ARM code | Work RAM 176×144 / 320×240 | Emulator 176×144 ms (I / P object / P pan) | Emulator 320×240 ms | Handset frames/s 176×144, bench GOP (object / pan) | qemu-arm P pan, k instructions (synthetic / natural) | Natural pan qp 8: bytes a P-VOP, Y dB |
|---|---|---|---|---|---|---|---|
| FW89's own (MIT), -Og as built | 10 KB | 84 / 244 KB | 60 / 21 / 46 | 160 / 67 / 123 | 10.6–14.1 / 5.3–7.1 | 4650 (-Og), 3578 (-O2) / 4027 (-O2) | 603, 32.8 |
| PacketVideo (AOSP `m4v_h263/enc`, Apache-2.0), -O2 | 105 KB code + 10 KB tables | 216 / 496 KB | 50 / 22 / 25 | 150 / 51 / 67 | 10.5–14.0 / 9.4–12.5 | 1258 / 1700 | 270, 33.0 |
| Xvid (GPL-2.0+) | not built: the image would become GPL-3.0 and need the owner's approval; its speed comes from x86 SIMD, which the ARM926 lacks | | | | | | |
| FFmpeg `mpeg4` (LGPL-2.1+) | not built: host C proxy 1.1× minih264e's time, slower than both above | | | | | | |

FW89's own encoder could not be made fast enough. -O2 saves about 20 %, but its full-pel diamond search and full DCT on every coded block remain the cost. PacketVideo's fast search (HTFM, candidate vectors, a zero-vector bias) and its partial DCTs cost 2.5 to 3.5 times fewer instructions on a pan. At the same quantiser it codes a pan in under half the bytes at the same PSNR, and stills and I-VOPs are on a par. Its knobs gain little: a search range of 8 or 4 saves 1–5 %, and half-pel is about 5 % of a P-VOP (kept on, as in the stock).

- **Choice: PacketVideo's encoder behind `enc_m4v`.** It is vendored unchanged in `third_party/codecs/pvm4venc` (PROVENANCE, its NOTICE as LICENSE, listed in About). `services/encode/src/m4v.c` drives it in MPEG-4 mode with these settings:
  - Simple Profile @ L3, without resync markers.
  - A constant quantiser set for each VOP, and I-VOPs on request.
  - Half-pel search, AC prediction, no 4-MV, no scene detection, no frame skipping.
  - A frame-rate grid as fine as the level allows, so the recorder's own times are kept.

  Its allocations (malloc, calloc and free, renamed in the archive) come from the caller's work memory while `enc_m4v_init` runs, and are refused afterwards. The calls are unchanged, with these differences:
  - Work memory grows to 216 KB at 176 × 144 and 496 KB at 320 × 240.
  - Sizes go up to CIF.
  - After `-ENOSPC` the next VOP is an I-VOP. The reference may hold the failed VOP, so the recorder's retry at a higher quantiser starts a fresh picture, and the recorder now marks it as a key sample.
  - A time closer than one grid step to the last is moved up (9 ms at 176 × 144, 26 ms at 320 × 240).

  It uses soft-float in its fast-matching statistics and rate set-up, which is not significant in the profile.
- **Recorder** (`test/emu/camera_record_test.py`, same image and scene as "Measured" above): 176 × 144 records 9.1 frames/s (the recorder's 10 frames/s ceiling) with the recorder busy 35 % of the time instead of 52 %. 320 × 240 records 7.8–7.9 frames/s instead of 5.1, still busy 98–99 %. On the handset (3–4 times slower) that is about 6.5–8.6 frames/s at 176 × 144 and 2–2.7 at 320 × 240. The stock gets 15 frames/s at 176 × 144 from the same encoder on the handset, so the 3–4 factor may be pessimistic for this code. Only `fw89 camera-bench video176` and a recording on the handset can confirm.
- **Not done:** H.263 short-header output (the stock's mode; PacketVideo has it, but it would change the MP4 sample entry), and a cheaper format-2 read (about 0.2 M instructions a 176 × 144 picture, in siecamera).

*Amended 2026-12-19 (owner notes on the recorder).* The owner's answers after the recorder was built, and what they changed:

- **"Keep"**: 320 × 240 stays offered on the handset as it is.
- **"Tolerate"**: a single late microphone read is no gap. audiod's capture ring times each block by its place in the stream on the clock of the recent read times (the least lag of the last 160 ms, doc/audiod.md "Capture", "Times"); a dropped block is still a gap of exactly its length, and one the DSP overwrote shows within 160 ms. This also removed the recorder's silence and cuts from ordinary read jitter: the NuttX tick is 10 ms, so the "4 ms" poll reads every 10–20 ms, beyond the recorder's 10 ms slack. Before it, `camera_record_test.py` inserted up to 2880 samples of silence under host load; after it, a recording's silence is 0 unless the emulated microphone itself delivered fewer samples than the time span (doc/emu-gaps/2026-12-19-mic-clock-under-load.md), which the test now allows for and checks against.
- **"Show preview but it can update even every 4th frame to save time"**: the Camera's preview is refreshed every fourth recorded picture at both sizes. Its conversion (the CIF frame to the 320 × 240 BGR preview) costs about 50 ms of the emulator a time, about as much as coding a 176 × 144 picture.
- **"Yes"** to a higher ceiling: the recorder takes up to 15 frames/s (the stock's rate, `FW89_RECORD_FPS`), still adapting to the measured coding time. The owner also accepted the PacketVideo encoder's extra RAM and code and the -ENOSPC key-frame change above. The host sync test now requires sound and picture within a 15 frames/s frame (67 ms); it measures 18–20 ms.

Measured with PacketVideo's encoder and the 15 frames/s ceiling (`test/emu/camera_record_test.py --preview N`, the test pattern, whose test mode now renders the real BGR preview conversion from it; debug EL71 image, memory timing; host load average 30–45; handset 3–4 times slower, from the recorder's busy share):

| Preview while recording | 176 × 144 emulator | 176 × 144 handset | 320 × 240 emulator | 320 × 240 handset |
|---|---|---|---|---|
| every picture | 8.8 frames/s (10 frames/s ceiling) | 2.2–3.0 | 4.7 | 1.2–1.6 |
| every 2nd (before) | 10.4, busy 78 % | 3.3–4.5 | 6.0, busy 99 % | 1.5–2.0 |
| **every 4th (now)** | **11.3–11.4, busy 63–67 %** | **4.2–6.0** | **6.5–6.9, busy 99 %** | **1.6–2.3** |
| none | 12.6, busy 48 % | 6.5–8.7 | 7.7 | 2.0–2.6 |

Every 4th instead of every 2nd gains about 10 % at 176 × 144 and 10–15 % at 320 × 240 in the emulator; on the handset, where 176 × 144 is no longer held back by the ceiling, about 30 % (3.3–4.5 to 4.2–6.0 frames/s). Three runs in a row at both sizes passed with the 1 kHz tone in every file. The camera's own capture time per frame is still not in these numbers (doc/emu-gaps/README.md, "Fixed upstream"); the preview's cost on the handset, and the frame rates with it, only the handset can confirm.

*Amended 2026-12-19 (owner: "Let's offer MJPG in AVI as an option in Camera settings. Also in settings add save location which opens a directory picker.")* Camera → Settings has *Video format*, MPEG-4 (MP4) by default or Motion JPEG (AVI), and *Save location*.

- **Container: AVI with the OpenDML index only** (`services/encode/src/avi.c`, MIT). Each stream has an `indx` super index (512 entries) and standard index chunks (`ix00`, `ix01`) of 1024 entries, reserved at full size at the start of each segment (900 video frames, 60 s) and filled in place at every sync point. The RIFF headers, `avih`, `strh` lengths, `dmlh` and the super indexes are rewritten at every sync point too (every 2 s, `FW89_RECORD_KEY_MS`), through the descriptor's `pwrite`; the header lives in RAM and only its changed fields are written. Past 1000 MiB the file goes on in `RIFF AVIX` parts, up to 4000 MiB (then `-EFBIG`). There is no `idx1`: it would have to be written at the end (lost on a crash) or reserved for an unknown length. Players without OpenDML support (AVI 1.0 only) lose the index of such a file; FFmpeg, VLC, Windows Media Player and mplayer read OpenDML.
- **Pictures:** baseline JPEG 4:2:0 at quality 80 from `enc_jpeg`, with its own DHT in every frame and no Exif (`enc_jpeg` is unchanged). A frame that does not fit the coded-picture buffer is coded again at half the quality, down to 10.
- **Sound: IMA ADPCM** (WAVE_FORMAT 0x0011), mono 8 kHz, 256-byte blocks of 505 samples, one block a chunk (32 kbit/s), from `services/encode/src/ima.c` (MIT). The owner ruled out AMR and uncompressed PCM. IMA ADPCM is decoded by every AVI player (Windows' own ACM codec included), costs almost nothing to encode and needs no library. AAC in AVI is not universally supported, and MP3 would need an encoder library (the permissive ones, Shine and the like, are slow fixed-point code), so neither was taken. **Owner decision:** IMA ADPCM, not AAC, is the sound of AVI recordings.
- **Variable frame rate:** AVI has one constant frame rate, 15 frames/s (`FW89_RECORD_FPS`). A picture goes into the slot its start time rounds to; empty `00dc` chunks (size 0, not a key frame: "repeat the last picture") fill the slots up to the next one. A picture whose start and end round to the same slot is left out (`dropped` in the recorder's statistics). Picture and sound stay within half a frame (33 ms); the host test measures +3 to −31 ms.
- **Crash safety:** a file cut anywhere holds valid headers and indexes up to the last sync point. FFmpeg (`check_rec.py`, cuts at 25 to 95 % and in 75 s files with several RIFF parts) plays every cut file to within about 2 s of the cut; it reports `overread` for a half-written last JPEG and goes on. VLC was not available here: from its documentation, it uses the OpenDML index when it is valid and offers to build an index by scanning when the file is broken (its "Damaged or incomplete AVI file" setting), so such a file plays up to the cut either way, not checked.
- **RAM and image size:** the writer's state is 35 KB of the recorder's work memory and the JPEG coder a few KB, where PacketVideo's MPEG-4 coder takes 216 / 496 KB. FFmpeg in the image already had the AVI demuxer, the MJPEG decoder and parser and the IMA ADPCM decoder: the player needs nothing more, and its size does not change.
- **Recordings** go to `VID_NNNN.avi`, numbered with the `.mp4` files of the same folder.

Measured (`test/emu/camera_record_test.py`, test pattern, preview every 4th picture, debug EL71 image; handset 3–4 times slower, from the recorder's busy share):

| Format | 176 × 144 emulator | 176 × 144 handset | 320 × 240 emulator | 320 × 240 handset | 6 s file, 176 × 144 / 320 × 240 |
|---|---|---|---|---|---|
| MPEG-4 (MP4) | 11.4 frames/s, busy 66 % | 4.3–5.7 | 6.6, busy 99 % | 1.7–2.2 | 32 / 62 KB |
| Motion JPEG (AVI) | 10.6, busy 98 % | 2.7–3.6 | 4.0, busy 99 % | 1.0–1.3 | 503 / 552 KB |

Motion JPEG costs more ARM time than PacketVideo's MPEG-4 on this scene (every picture is a full intra frame) and its files are 8–16 times larger. It is offered for compatibility (any player, frame-exact editing), not speed.

- **Save location:** one folder for photos and videos, as the stock has one storage choice for both (doc/hw/camera-stock.md, "Video recording"). It is chosen in the folder picker (`fw89_folder_pick`, SDK 0.55, doc/ui/README.md "Folder picker"), which can make a new folder; *Default* keeps Pictures and Videos on the card while it is in, else on the phone. A chosen folder that is missing (deleted, or on the card while it is out) is not made again: the photo or video goes to the default folder and the Camera says *Folder missing*. Numbers go on per folder.

*Amended 2026-12-20 (owner: "is there a better recording codec than MPEG-4 Part 2? Switch only if one clearly wins on the handset estimate").* **No: MPEG-4 Part 2 with PacketVideo's encoder stays,** and Motion JPEG in AVI stays the compatibility option. Nothing was added to the image. Full results: [doc/spikes/2026-12-20-recording-codecs.md](spikes/2026-12-20-recording-codecs.md); harness: `tools/video/reccodecs/`.

- **Method:** seven 15 frames/s sequences (the test pattern, camera-bench's scenes, sensor noise on a still, Xiph's akiyo, foreman and mobile) at 176 × 144 and 320 × 240; bit rate at MPEG-4's PSNR and SSIM at the recorder's quantiser; ARM926 instructions per frame under qemu-arm, plus emulator times from `camera-bench` for PacketVideo's H.264.
- **PacketVideo's H.264 encoder** (Apache-2.0, AOSP until 2017): files 14–19 % smaller for 2.6–2.9 times MPEG-4's encoder time (emulator, 176 × 144: P frames 77–81 ms against 26–33). In the recorder loop that is about 2.2–2.9 frames/s on the handset at 176 × 144 instead of 4.3–5.7. With quarter-pel it saves about a third, at 5 times the time. FW89's player shows H.264 at 320 × 240 at only about 3 frames/s.
- **Intra-only H.264:** 5 times MPEG-4's bits and 4–8 times its work. **No motion search** (MPEG-4 or H.264): at most 10 % fewer instructions on still content, 2–17 times the bits on any pan.
- **VP8** (libvpx, BSD): 3.3–3.7 times the work for equal files, 7–9 times for a third smaller files. It needs 1.3–2.9 MB of RAM and a WebM muxer. **minih264e:** about MPEG-4's file size on natural content at three times the work.
- **No copyleft encoder** was proposed; the first amendment's finding on x264 and FFmpeg's encoders stands.
- **Through the camera** (since emulator dd0ab6e4fe: `siemens-el71+ov9650`, `--camera video:` foreman and mobile, `tools/video/reccodecs/record_camera.py`): MPEG-4 records 4.2–4.6 frames/s at 176 × 144 and 2.5–3.0 at 320 × 240 in the emulator, busy 99 %, and Motion JPEG about the same. A picture costs about 160 ms more than from the test pattern, so the capture path, not the encoder (about 40 ms), sets the rate there. Whether the handset's capture costs the same is unknown; it is the place to look for a faster recorder.

*Amended 2026-12-20 (owner: 176 × 144 is a centre cut of the 320 × 240 preview, not scaled; "the fps is also really low", the stock records 176 × 144 at 15; the camera tests move to the emulator's camera model, emulator `dd0ab6e4fe`):*

- **Continuous capture from the FRAME interrupt.** The recorder waited for each picture: one CIF single-frame capture, polled with the 10 ms OS tick, then the conversion and the encoding. The CIF only starts at a frame start and the OV9650's blanking between frames is about 1 ms, so a capture started after the last one ended had missed the next frame: every other sensor frame was lost and the wait was 120–150 ms a picture. siecamera now streams (`siecamera_stream_*`): three DMA buffers, the CIF re-armed for the next frame from its FRAME interrupt (VIC 139, ERR 140; the bsp's validated CIF tests, commit `dcbb44a`: "a buffer set after FRAME takes the next frame"), into a buffer that is neither the reader's nor the newest frame's. `camera_video_frame` takes the newest frame and the CIF writes the next meanwhile. The preview and the viewfinder use the same stream; a still stops it. The extra two preview buffers cost 230 KB of DMA memory while the camera is open. Without the interrupt (a port without `irq`) the platform falls back to single frames, overlapped (the next started before the current one is read).
- **A picture's time** is the end of its CIF frame (`camera_frame_age_us`), not when the recorder took it.
- **176 × 144 has the field of view of 320 × 240** less the sides: the preview's whole height at 11:9, its centre 293 × 240, scaled by 3/5 to the nearest sample straight from the CIF's format 2 (`siecamera_scale_pair`, per-column offsets, no unpacking). The stock's own 176 × 144 row (format 4) stays unused: its layout is unknown.
- **Frame rate ceiling.** The stock's OV9650 tables (CLKRC 0x80, PCLK 48 MHz from the 12 MHz clock, 320 dummy pixels a line from EXHCH/EXHCL, 1050 lines) give 80.5 ms a frame, 12.4 frames/s: the sensor, not FW89, caps a recording below 15 frames/s. The stock's recording mode (sensor mode 6, table 15) writes only 0x3F = 0xF0 (edge enhancement), no timing, so no stock sensor mode is faster; the MT9M111 (sensor 10, the owner's handset) has its own timing, which only the handset shows.
- **Where the time goes.** The recorder prints a second line at the end: `record: per picture X ms: capture X, convert X, encode X, write X, sound X, preview X, pacing X` (capture: waiting for the frame; convert: reading the picture's pairs; encode: the codec, less the writes; sound: draining the microphone; preview: the BGR preview, every PREVIEW-th picture; pacing: the sleep to the 15 frames/s slot). "busy" in the first line is everything but pacing, so it includes the capture wait: the handset's busy 96–98 % before this change was mostly waiting for the CIF. "cut" counts microphone samples older than their place in the codec's input, dropped: at the start, the audio from before the first picture's time (MP4 also the AAC encoder's 1760-sample priming delay), about 3200 samples in MP4 and 1300–1600 in AVI here; the owner's 2720 and 800/1120 are this start trim, no loss within the recording. `fw89 camera-bench cif` times the camera path alone (frame rate, wait, conversion, preview at both sizes) for the handset.

Measured (`test/emu/camera_record_cam_test.py`: the emulated OV9650 seeing test/emu/camera_input.py's clip, micfeed's tone, preview every 4th picture, debug EL71 image with `siemens-el71+ov9650`, memory timing; ms a picture):

| Recording | Before: frames/s, ms (capture wait, convert, encode) | After: frames/s, ms (capture wait, convert, encode, preview, pacing), busy |
|---|---|---|
| MP4 176 × 144 | 5.4, 187 (128, 8.2 cut, 31) | 11.9, 84 (24, 2.7 scaled, 17, 8.7, 27), 67 % |
| MP4 320 × 240 | 3.4, 292 (145, 16.8, 106) | 9.5, 105 (3.7, 12.7, 71, 9.2, 1), 98 % |
| AVI 176 × 144 | 5.3, 187 (118, 9.0, 48) | 11.8, 85 (4.3, 2.7, 47, 8.1, 20), 75 % |
| AVI 320 × 240 | 3.1, 326 (151, 16.7, 137) | 5.8, 172 (5.2, 11.8, 140, 8.0, 0), 99 % |

The files' own frame rates (from their timestamps) are 12.4, 9.9, 12.2 and 6.0 frames/s. `fw89 camera-bench cif`: 12.3–12.4 frames/s at both sizes with no encoding; conversion 10.9 ms at 320 × 240 and 2.7 ms at 176 × 144; the BGR preview 33–34 ms each time it is made. The E71 gives the same within 3 %.

The handset: the owner's recordings before this change took 262, 173, 162 and 236 ms a picture (MP4 320 × 240, MP4 176 × 144, AVI 176 × 144, AVI 320 × 240), within 10–20 % of the emulator's "before" column, where the capture wait (sensor time, not ARM time) was half or more. With the ARM's part 3–4 times longer and at least one sensor frame a picture, the "after" column is about 7.7–10.3 frames/s (MP4 176 × 144), 2.5–3.3 (MP4 320 × 240), 4.1–5.5 (AVI 176 × 144) and 1.5–2.0 (AVI 320 × 240); the "before" handset numbers suggest the factor is nearer 1–2 for this code, which would put 176 × 144 near the sensor's limit. Emulator-verified: the stream, the interrupt handling, the geometry and scaling, the timing, all with the OV9650 model. Handset only: the MT9M111's frame period, its behaviour under continuous capture, and the real costs (doc/emu-gaps/2026-12-20-no-mt9m111.md). The 15 frames/s target needs a faster sensor timing than the stock's tables give; no table change was made.

*Amended 2026-12-20 (owner's answers: the sensor timing for at least 15 frames/s from the public datasheets, for video only, stills at the stock's; 230 KB of extra DMA memory and nearest-sample 176 × 144 accepted; "Yes" to the preview every 8th picture):*

- **Sensor timing for video** (doc/hw/camera-sensors.md, facts with sources). The stock's tables run the OV9650 and OV9655 with 320 dummy pixels a line (80.5 ms a frame, 12.4 frames/s) and the MT9M111 at 69.0 ms (14.5 frames/s). `siecamera_video_timing` switches the viewfinder and recordings to the datasheets' own SXGA timing at the same 1280 × 1024 read-out, so geometry, field of view and conversion are unchanged: OmniVision without dummy pixels (66.5 ms, 15.04 frames/s), MT9M111 with the least full-power horizontal blanking (202) and 22 rows of vertical blanking (65.4 ms, 15.3 frames/s). A VGA or skipped read-out (30 frames/s) was not chosen: it changes the CIF geometry and the field of view, and the emulator's model reads out only SXGA. Stills and raw dumps restore the stock's values first and skip the next frame. Exposure (rows) and the flicker filter's step (rows) are rescaled at each switch so they keep their time.
- **Dark scenes.** A shorter frame shortens the longest exposure at full rate (OV9650 −17 %, MT9M111 −5 %). The OmniVision sensors get night mode (COM11[7], at most half the rate) for video: in low light they drop to about 7.5 frames/s with up to twice the exposure, where the stock stays at 12.4 frames/s with 80.5 ms. The MT9M111 keeps the stock's own AE zone limit, which already lets its rate halve in the dark. Recordings carry each picture's time, so a lower rate plays correctly.
- **Recorder pacing** on a fixed schedule: the sleep to the next 15 frames/s slot wakes up to an OS tick (10 ms) late, and the next slot was counted from the late wake-up, so a picture took 80–83 ms even when the sensor and the work allowed 66.7. Now a late wake-up does not move the following slots.
- **The preview while recording every 8th picture** (the owner, 2026-12-20, amending "it can update even every 4th frame"): it costs 32–34 ms each time in the emulator.
- **Handset checks.** `fw89 camera-bench cif` prints the sensor's frame period measured between the CIF's frame interrupts and the one its registers give; every stream's end logs `camera: stream N frames, X ms apart (shortest Y)`, and each switch logs the timing registers (on the MT9M111 also the GCCR read back, which the public documents do not settle).

Measured (`test/emu/camera_record_cam_test.py`, same image, clip and microphone as the amendment above, preview every 8th picture; frames/s by the recorder's count, then by the file's timestamps):

| Recording | Before (12.4 frames/s sensor, preview every 4th) | Now (15.04 frames/s sensor, fixed pacing, preview every 8th) | Now: ms a picture (capture wait, convert, encode, preview, pacing), busy | Handset (3–4x) |
|---|---|---|---|---|
| MP4 176 × 144 | 11.9 / 12.4 | **14.1 / 14.7** | 70.8 (3.1, 2.8, 17.8, 4.3, 39.6), 43 % | 8.9–11.9 |
| MP4 320 × 240 | 9.5 / 9.9 | **11.2 / 11.7** | 89.4 (4.1, 12.2, 61.4, 4.6, 0.5), 98 % | 2.9–3.9 |
| AVI 176 × 144 | 11.8 / 12.2 | **13.7 / 14.3** | 73.2 (5.1, 2.8, 48.0, 4.2, 9.7), 85 % | 4.3–5.7 |
| AVI 320 × 240 | 5.8 / 6.0 | 5.9 / 6.2 | 169.4 (6.9, 11.9, 141.0, 4.5, 0), 99 % | 1.5–2.1 |

`fw89 camera-bench cif`: 15.0 frames/s at both sizes without encoding (12.3–12.4 before), the sensor's frame 66.3 ms measured, 66.5 ms by its registers. The 320 × 240 sizes are bound by the encoders. Emulator-verified: the OV9650's frame period, the switch for stills (photos unchanged at every size), the recordings. Register values only (host tests; the model has no exposure, doc/emu-gaps/2026-12-20-ov9650-no-exposure.md): the exposure and banding rescaling, night mode. Handset only: the OV9655, the MT9M111 (period, context, exposure after a switch), the dark-scene behaviour.

*Amended 2026-12-20 (owner: "Camera crashes"; "camera app is very laggy at least on video tab, even settings take multiple [presses] to open, starting recording takes ~10 seconds sometimes. It's unusable"; the handset log of FW89 f1e97b12, EL71 with the MT9M111). Branch fw89-camera-drain, amends D135's "blocks reopening after a failed drain":*

- **The CIF is stopped while the sensor still clocks it.** `siecamera_power_down` turned MCLK and the sensor's supply off first (the stock's shutdown order, `A051A644`) and then drained the CIF. With the stream running a frame is always in progress, and without the pixel clock the handset's CIF never ends it: CIF_STAT busy stayed set, the 500 ms drain timed out at every close (`camera: CIF drain timed out` 0.52 s after the stream's last line, twice) and every later open answered -EBUSY until a reboot. The stock never gets there: it stops and drains a stream on its cancel path (`A051AFC4`) or the still preparation (`A051AA98`) before the shutdown (doc/hw/camera-stock.md, CIF step 4). siecamera now stops the stream (or the pending frame) and drains first, then powers down in the stock's order. Every other stop (a still, a dump, a stream error, a new start) already ran with the sensor clocking.
- **A stall ends at the next start.** No CIF reset is known (the stock has none: it reinitialises its descriptor ring in software after the drain), so a CIF that still will not stop keeps its buffer, which stays allocated as before, and the next `siecamera_power_up` (or detect) powers the sensor, programs it and drains again with the clock running; when the CIF stops, the stall is over (`camera: CIF stopped after the sensor clock returned`) and the camera opens on the buffers it kept. While it still will not stop, each open answers -EBUSY and tries again; a clocked drain at close also ends the stall. Checked only by the host fakes (siecamera's and `test/host/hal/fake/test_camera.c`, whose begun frame ends only with MCLK and the supply on): the emulator's CIF ends the frame anyway (doc/emu-gaps/2026-12-20-cif-stops-without-pixel-clock.md).
- **The Camera's worker runs below the UI.** Every FW89 thread is SCHED_FIFO without time slices (D127), and the worker that takes, converts and shows the viewfinder's frames ran at the UI's 100. At the 15 frames/s video timing the handset's work per frame (about 95 ms: 200 of 268 frames taken in 19 s) is longer than the sensor's 66 ms, so a frame was always waiting and the worker never let the UI run: 7.4 s from the stream's start to the first viewfinder frame on screen, keys lost or seconds late. The worker now runs at 90; the viewfinder takes at most 8 frames a second (125 ms, the UI redraws every 80 ms) and none while Settings is open; Recording shows the moment its key is read (the worker opens the file and starts meanwhile; a second press before it started cancels it). Recording itself is unchanged (preview every 8th picture, the recorder's own pacing).
- **Measured** (`test/emu/camera-latency.walk`, EL71 with the OV9650 seeing image:shapes; each key from its scan to its frame on screen, the new `queued` of `ui-stats` plus its total). With `--icount shift=4,sleep=off`, slower than the handset for this work (the 176 × 144 MP4 encode 8x the plain emulator's, the handset's 1.7x):

| Key in the Camera | Before (queued) | Now (queued) | Plain emulator, before / now |
|---|---|---|---|
| right: Video | 1079 ms (945) | 70 ms (0.1) | 75 / 43 ms |
| left soft key: Settings opens | 1160 ms (1039) | 121 ms (0.1) | 89 / 62 ms |
| down in Settings | 289 ms (280) | 8 ms (0.1) | 4 / 4 ms |
| right soft key: back to the viewfinder | 4611 ms (3402) | 63 ms (0.1) | 36 / 36 ms |
| centre: start recording | no frame within 10 s | 56 ms (0.1) | (frame at the next timer) / 37 ms |

  The plain emulator is fast enough that the worker waits for frames, which is why no test saw it. check.sh `camera-latency` runs the walk with icount and a 400 ms budget a key.

## D141. The battery level follows the battery: the stock's average and measurement, rested readings correct the offsets (amends D45)

*2026-12-19, the fw89-battery-percent branch, an owner-approved bug task ("the shown percent
follows the battery while discharging, smoothed like the stock's gauge if the stock smooths";
"charging percent is reporting-only and only rises" stays). Not yet checked on a handset.*

**Context:** on the owner's EL71 (image 7bcc2e0d debug) the level stayed at 52 % for 8 minutes of
heavy use and the next start showed 24 %. The camera ran during the gauge's first 2 minutes; D45's
learning kept the largest drop of those 2 minutes, the camera's, as the offset under load for the
whole session, and learned the offset without load against the raised estimate at the next
screen-off; the estimate stayed above the rested start, so no reading lowered the level
([powerd.md](powerd.md), "Why the level now follows the battery"). Readings ran every 5 s
throughout (the start's lines, and a change logged at 266 s in the next session): not the
services rework's sampling.

**Decision:**
- a learning holds the estimate for its 2 minutes and keeps the drop at its end, not the largest;
- a step of 30 mV in the median within 5 readings of one load opens a learning (a load that started
  or ended), so the camera or a clock change is not discharge;
- readings without load for a minute are the rested voltage, as the start's first one is: a
  learning that ends there sets the offset without load to 0 and, if it began under load, lowers
  the offset under load by what it held and restarts the average at the rested voltage;
- the median takes only the current load's readings;
- the estimate goes through the stock's class average without load (battery.md fact 38: a
  slew-limited ring of 10 on the 5 s tick), and the capacity is measured every 60 s (5 s at 10 or
  below), only lowering it, as the stock's (facts 17, 22, 40); D45's 2-minute exponential and its
  1 point a minute are gone. With a charger the same average follows L; a fault starting or ending
  with the cable in restarts the readings as a plug does;
- one rate-limited line (at most every 10 minutes) when the level shown and the median reading's
  level differ by more than 20 points: `powerd: gauge differs …`.

**Alternatives:** keeping 1 point a minute (a 28-point error takes half an hour to show, and the
stock has no such limit); dropping the offsets (the 2026-12-11 and 2026-12-12 sessions sagged
150-500 mV under FW89's load then); a cap of the estimate at the last rested voltage alone (the
offset stays wrong under load until the next rest).

**Consequences:** the level can fall several points at one measurement, as the stock's does; a slow
unclassified load is discharge at the stock's rate (up to about 40 mV a minute) instead of 1 point a
minute; discharge during a learning shows at the next rested minute or the next start, so a phone
kept lit with a heavy load at the end of its start's 2 minutes still reads high until it rests.
Hardware has to confirm the screen's real sag on this image (under 20 mV in the owner's next start)
and that a minute of screen-off is enough rest for the readings to stand for the rested voltage.

## D-next. The SCCU sleep while layer 1 is off

*Proposed by T4.3c, 2026-12-19, for the owner's "Also plan deep sleep while GSM is off, stock
doesn't have it" (2026-12-19). Implementation requested 2026-12-20. Facts: [hw/clocks.md](hw/clocks.md)
"SCCU sleep" (facts 27–45), [hw/watchdog.md](hw/watchdog.md).*

When layer 1 releases the TPU, platform/cpu runs a frame timer in its place. RF setup
reserves the TPU before initializing the transceiver. During search or any other active
layer-1 operation, only layer 1 may offer frames. A missing cell alone never overrides its veto.

- **Wake sources:** the OS's next timer (D86 as amended, no timer deferral, with a fixed
  ceiling of 476 frames instead of a paging period), the PMIC watchdog (the "WADO" client,
  2.2 s), keys (HWWAKEUP KPD_EN), the RTC alarm (RTC_EN), the SIM (SIM_EN), and the charger and
  accessory interrupts through bit 16 (the emulator's ICU_EN) or the S75's EXT_EN.
- **The frame count without a TPU schedule:** the SCCU counts TDMA frames on the 32 kHz crystal
  (NQTZ, fact 34) and needs no layer-1 event, but fact 29's alignment (a 6.5 MHz wait ended by
  TPU INT0) and fact 33's way out (the pre-wake-up, then a WFI for the TPU's frame interrupt)
  need the TPU's frame interrupt. So the TPU's frame counter runs (as `hal_tpu` starts it for
  layer 1) with no frame program and no RF: INT0 every frame, nothing else. The GSM clock then
  runs between sleeps; during them HWACTDI stops it (fact 43).
- **The 32 kHz reference** (fact 41) is measured against the GSM clock: once at boot with the TPU
  started, and again when the temperature or the time since the last measurement asks (the stock
  measures only while layer 1 synchronises; how often a phone needs it is unknown).
- **How long one sleep can be:** the watchdog's 2.2 s (476 frames) bounds it, below the stock's
  0x21D (fact 29) and far below the 0x2000 of the stock's mode 5 (fact 27). Longer would need the
  PMIC watchdog's period changed (the emulator's PMIC doubles 2954 ms per step of POWER.WDT_TIME;
  the stock never writes it, watchdog.md fact 12) or the watchdog off, which D34's hang protection
  forbids.
- **The stock never does this:** every step except the TPU running without layer 1 is the
  stock's (fact 31's routine, fact 33's way out, fact 30's clients). The stock's mode 5 (fact 27:
  every TPU interrupt masked, a sleep of up to 0x2000 frames) is a command path with a caller-supplied count (clocks.md fact 49).

**The time across long sleeps** (owner, 2026-12-19: "Yes", to be built with this decision; the
stock does none of it):

1. **Re-anchor the system time to the PMIC RTC regularly:** at most every few minutes, and at every
   wake-up from a sleep longer than a set limit, so FW89's time can't drift further than the
   RTC's own.
2. **Correct the RTC itself:** estimate the 32 kHz crystal's error from the 26 MHz measurements
   (the reference measurement of fact 41) and trim the RTC with the PMIC's calibration register if
   it has one (not yet looked for); else apply the correction in software when re-anchoring.
3. **Recalibrate the 32 kHz reference every 15 minutes** and whenever the temperature moves by
   more than 5 °C (this replaces "when the temperature or the time asks" above).

**Implementation.** The first powerd sample enables the fallback. Powerd samples board
temperature every five seconds. With the TPU running, the governor checks the reference before
sleep. On a new valid measurement, every two minutes thereafter and after sleeps of at least
one second, the next idle pass samples CNT and T14 and adjusts CLOCK_REALTIME alone. The
SGOLD2 RTC has no documented continuous trim in FW89. Software accumulates the correction from
REFOUT between samples (clocks.md facts 41 and 46). Setting the time resets that correction.
The RTC alarm register retains its existing time-set marker (rtc.md). FW89 has no UI alarm
scheduler in this tree. The hardware wake mask is unchanged.

**Emulator checks.** `test/emu/sccu_off_test.py` switches GSM off on EL71, S75 and S68,
checks the screen-off sleeps, PM_WADOG gaps, time, key and charger wake, and restarts GSM
through DRX. `fw89 sleep` reports `client=0 timer=1` while the fallback owns the TPU and
`client=1 timer=0` after the handoff. The RTC interrupt is enabled alongside SCCU_WAKE
(clocks.md fact 50). The S68 alarm check used a temporary alarm in the emulator.

**On a phone, still to check** with the owner present: radio-off current, the crystal correction
over time and temperature, key, charger and RTC wake with the screen off, and an hour without
a watchdog shutdown.

## D142. One selected Bluetooth peer and service per session (extends D94)

The BRF6150 worker owns the single ACL, multiplexes SDP and profile channels,
and requires an encrypted link before profile data. The phone authorizes a
particular device for five minutes. A pairing or SDP connection may close before
the service opens without extending that window. A bond identifies a peer.
Keep 64 bonds, require explicit removal at capacity and store device
preferences separately from the key records. The controller uses legacy PIN pairing.

When idle, FW89 accepts an incoming ACL to meet the controller deadline. The
system UI requests initial pairing approval or a service choice if needed.
The worker holds authentication and channel requests for up to 45 seconds.
Reject, timeout and remote disconnect discard the offer. Ask for digits
only on an HCI PIN Code Request. Separate service selection from the PIN
so a computer can supply the PIN first and saved keys need no PIN dialog. Pair only saves the
bond after encryption and closes the link. A new connection can use the same
key for a different service. A radio restart restores the owner's last on/off choice.
Store the selected mode independently of the successful profile history,
advertised services, device type, name and outgoing auto-connect preference.
When a peer ends an established connection, suspend outgoing automatic
attempts for that bond until the next Bluetooth start. Keep this pause in
RAM so it survives a scan while leaving the saved preference intact. A radio
timeout remains eligible for retry.
On 2026-12-21 the owner chose automatic acceptance of the selected incoming
mode for each authenticated peer. Use the saved file access level. A bond
alone has no selected mode. Explicit Disconnect suspends outgoing retries.
Use tethering and Headphones are the two outgoing modes.

Use the pairing ACL for a best-effort SDP query after encryption. Publish
pairing success immediately. Limit discovery to five seconds, yield to a
user operation or incoming page and keep previous results on failure.
Skip this query for dedicated audio devices. Mode selection saves the
choice without initiating a connection. Connect starts the selected mode.

On 2026-12-21 the owner replaced the Logs drive with normal access to
Data/fw89var. Its contents, including logs, settings and keys, follow the
same read-only or read/write permission as Data.

Files sends one selected file to a bonded peer over encrypted Object Push.
With an active service, ask once before switching. Match confirmation
against the session number, queue the new service and let the worker
close the old link before starting it. Cancel keeps the existing connection.
Give the queued request priority over automatic reconnect. A file send
does not replace the remembered service.
Discover the RFCOMM channel with SDP. Report completion only after the final
PUT acknowledgement. The outgoing client shares the RFCOMM frame codec
with the file server and does not grant access to a folder.

Inquire for eight 1.28-second periods on the first search and sixteen on
retries without a controller result limit. Stop on user cancellation or
an incoming page. Listen for inquiries every 640 ms where supported and
advertise the Gamepad class while waiting for a HID host. Keep
up to 32 distinct results for each Add device search. Separate saved bonds
from discovery. Selecting a device can stop an active inquiry and queue
pairing on the controller worker. Only a saved device offers services.
My device stores a UTF-8 name and discoverability independently of bonds. The new SDK lookup leaves the original eight-device status ABI intact.

For outgoing headphone connections inspect the supported endpoints and
remember a codec preference per bond. Automatic prefers a matching MPEG-4 LC
endpoint for a current stereo AAC source with flat EQ. Otherwise it prefers
SBC and falls back to AAC.
This avoids running the software AAC encoder alongside the music decoder
when the headset accepts SBC. PC audio still accepts either codec.
The FIFO worker yields between media packets and briefly sleeps on a
sustained backlog so the UI and background decoder both get CPU time.
The watchdog deadlines stay unchanged.

For SBC, target three frames per 339-byte ACL buffer. Limit the bitpool
to 47 unless the peer requires a higher minimum. This keeps joint stereo
at 321 kb/s at 48 kHz and leaves space for the packet headers. The media
MTU can require fewer frames. Use a direct resampling table for 44.1 and
48 kHz conversion so a sink choosing the other clock does not overload
the decoder. See [audio](audiod.md#output-format-resampling-and-gapless).

Use the stock 921600 baud target with reset fallback. Allow faster UART
rates for one Bluetooth session after controller readback verification.
This keeps an unreliable rate from surviving restart while allowing file
and audio tests on a handset. Use interrupt-driven USART1 refills to free
the ARM during A2DP transmission. Keep AVRCP on its own L2CAP channel
and send media commands through the bus so a busy player cannot block H4.
Use the DSP worker's adjacent PENDING and DONE words to check for completed
jobs when the notification times out. Only accept a missing notification
with PENDING clear and exactly one new completion. Preserve the existing
bounded ARM fallback for stalled jobs.

Reuse the file server with restricted roots
and keep the phone NAP role independent
of routing direction. SSH is opt-in per PAN session with phone-generated
credentials and optional key-only authentication. See [Bluetooth](bluetooth.md)
and [SSH](pan-ssh.md) for behavior and limits.

### Wireless audio processing

Use the FW89 gain script for the digital volume curve on Bluetooth unless
the peer has confirmed absolute volume during AAC passthrough.
Apply it in the synthesis FIFO for direct MP3/AAC-LC to SBC and in the PCM
mixer for other wireless paths. Keep Bluetooth packet handling on ARM.
The script configures gain. The DSP worker performs synthesis and subband
analysis. See [headset playback](hw/bluetooth.md#dsp-path-for-headset-playback)
and the [stock dispatch investigation](hw/audio-scripts.md#dispatch-in-the-0801-firmware).

## D143. A smaller system log, its switch, and the store job below the log writer

Owner, 2026-12-21, after reading the logs of an EL71: fewer lines, an option to turn logging off,
the screen off 3 s after the keypad locks, and no hang when the task switcher's key is pressed
while apps are updated.

- **What the log leaves out.** `platform_log_console()` writes to the serial console only: the
  emulator's tests read a line per key and per charging check there, a phone's log has no use for
  them. In `dmesg.log`: a key's `ui-stats:` line only from 300 ms between its scan and its frame
  (normal keys of the EL71 take 160–290 ms, the lag worth a look was 842 ms); of charging what
  `charge_report()` picks ([powerd.md](powerd.md), "Reports"); no `cpu:` line when only the SIM's
  wait level changes; the S66's and S65's `sgold: key release` not at all.
- **Developer → Logging** (`FW89_SYS_LOGGING`, on by default, back on with Reset settings): off,
  the RAM ring takes nothing and neither `dmesg.log` nor `powerd-charge.log` is written. The
  switch is the file `/data/fw89var/logs/off`, not a setting, because the log starts before the
  settings do. Crash reports are written all the same.
- **The screen after the lock.** `POWERD_REQ_SCREEN_OFF` takes a delay; the policy drops it at any
  activity. The UI sends 3000 ms when the keypad locks, by `#` or by the auto-lock.
- **The hang.** The store's job polls the flash at priority 80 for as long as the update takes
  (over 20 s on a phone after a firmware update). The log writer, at 60, could hold `/data`'s lock
  and never get to run; the idle screen asks `/data` for the media count, waited for that lock,
  and the watchdog switched the phone off after 20 s. NuttX's priority inheritance is off. The job
  now runs at 55, below every thread that writes `/data` in the background, and rests a tick every
  100 ms for the ones below it. Reproduced in the emulator with a phone's program times
  (`wdt: ui missed its heartbeat for 21366 ms`) and gone with the change.
- **The task switcher's key** does nothing while the update's progress is on the screen.

## D144. What a messenger needed of the SDK (0.68)

The Telegram client is a package of its own repository (D131's kind: nothing of it is in the
image). What it could not do with SDK 0.67 was added here only where any app may want it; its
protocol, bubbles and pictures stay with it.

- **Shared, not copied.** Files knew which app opens which file, and Files and Music each had a list
  of audio extensions. Both facts moved to `ui/sdk/open_file.c` (`fw89_file_kind`,
  `fw89_open_file`), which they now use too. It never starts or installs a program: what came from
  the network is opened by the user, in Files. The file picker is the folder picker with files.
- **Bubbles are panels.** There is no message widget. A panel can now be told a box's width and a
  text's number of lines, and an app can measure a wrapped text, so an app lays out its own.
- **Emoji come as a library** (`emoji.h`), as the CJK font does (D131): 420 KB in the apps area for
  those who want them, nothing in the image, and every text of the UI has them while the library is
  installed. A glyph has a palette of 16 colours; one is unpacked at a time. Sequences are drawn as
  their parts. While the library is open the symbol table of the prose editors has a page of them.
- **TCP write buffers** (`net.defconfig`). Without them NuttX's `send()` waits for the other side's
  acknowledgement with no limit, on a non-blocking socket too, and `poll()` calls every socket
  writable. The SDK says an app may use sockets on the UI thread; the first that did froze the UI
  when the radio lost a packet, and the watchdog switched the phone off (`wdt: ui missed its
  heartbeat for 21449 ms`, EL71 in the emulator). A connection may queue 4 KB, and the buffer pool
  grew from 64 to 96 (6 KB of RAM), so that an upload leaves some to receive with. A buffered
  connection also holds two of the stack's callbacks, for two minutes after its close too: with the
  fixed 16 the eighth page of a browser made `poll()` fail with `EBUSY`. They are now allocated as
  needed (`NET_ALLOC_DEVIF_CALLBACKS`); 8 TCP and 8 UDP connections are the limit.
- **A running package comes to the front.** Picking an installed app in Apps that runs in the
  background answered "already running"; now it does what a built-in app does.

## D-next. USB mass storage on SGOLD2 (proposed)

Before the first configuration, allow one fresh attachment after three
seconds without control traffic at address zero. A charge-only connection
must not cause repeated retries. Leave configured sessions alone through
host resets until physical detach.

*2026-12-20. The owner asks for automatic detection, every disk visible,
exclusive write access in normal use and a specific reason for any read-only disk.*

On USB power, check for a serial adapter on the S75 before starting the
[PMB8876 device controller](hw/usb.md). Keep a powered UART adapter
in serial mode while present. Recheck the S75 connector while powered
so a cable change can start USB even without a new charger event.
Require stable native cable inputs and no received UART data during
that check. Once USB takes the connector, wake
the OBEX reader to end any previous serial session. Wait for the
host to select a configuration before taking storage away from the phone.
Announce one removable logical unit per internal sieffs mount (data, cache,
config where present) and one for the card slot on phones with a slot.
An empty slot reports no medium. Each disk returns to the phone on eject,
or on disconnect if the host did not eject it.

- Follow the BSP CDC ACM example for clock selection, controller reset
  and bulk endpoints. Keep mass storage descriptors. On S75, follow the
  [stock connector order](hw/usb.md#s75-connector-order). Initialize
  SUPPLY_ENABLE_1 and SUPPLY_ENABLE_2 together at boot before the SIM
  service starts. Only touch the USB bits in SUPPLY_ENABLE_2 on cable
  changes so an active SIM keeps its supply. Release the
  console pins for the full disconnect interval, isolate the serial
  switch, enable the PHY and prepare endpoint zero before the pull-up.
  Restore the pins on detach. Leave the accessory ID pins as inputs, except
  DCD on the S75, which goes high before USB [as the stock's cable driver
  has it](hw/usb.md#the-stocks-cable-driver-and-dcd).
  Set the 104 MHz PLL at boot. On S75 keep phase 4 at 96 MHz and divide
  by two for USB, as in both [stock backups](hw/usb.md#two-stock-backups-of-the-affected-s75).
  Keep USBHS1 asserted while waiting for a host. Other models switch phase 4
  to 48 MHz under the card lock for the session. This limits card transfers
  to 12 MHz and requires adjusting CLKOUT2 to preserve the camera's clock.
- Keep the PLL running through enumeration and disk access. The USB worker
  vetoes SCCU sleep (D86) for the session. USB IRQ 25 wakes the worker for
  endpoint zero and bus events. Handle SET_ADDRESS in thread context since
  the BSP waits up to 50 ms for the status stage.
- Unmount a card for direct sector reads and writes. Leave it visible with
  write protection if unmount still fails after retrying busy files for half
  a second or the pager is executing from it (D89).
  Changing those sectors could replace code under the running firmware.
- For each internal disk, claim the mount for the USB worker, keeping local
  readers from doing I/O during the session. Retry a busy claim for half a
  second. An outstanding writer or read-only mount forces write protection
  for that disk. Log the reason. The remaining disks keep their own access mode.
- A PC cannot mount sieffs directly. Build a sparse FAT16 view, reading
  unchanged sectors from the phone's files. Skip and log dangling entries
  and names FAT cannot represent. Leave them on the phone. Cache changes in
  RAM and spill large transfers to the same volume. On
  synchronize, eject or disconnect, check cluster chains, stage changed
  files and apply renames and deletions. The host never gets raw internal flash access.
- Spill each run of sectors to its own temporary file (`.fw89-N.t`), what RAM holds of the run
  first. A new file that fills one is trimmed and renamed, not copied: a volume needs no room for it
  twice, and eject doesn't write it again. Move the rest out of a shared one from its end. A
  temporary file a power cut left is deleted at the next connection.
- A write the volume refuses costs the files it belongs to, not the session: they stay as they were,
  the others are saved, and synchronize reports an error, the phone after an eject. Nothing is saved if such a file has
  data of one the host renamed or deleted. What the host deletes makes room on the volume only when it
  synchronizes or ejects.
- *2026-12-23, the owner:* the phone shows what the drive does (`apps/usb`,
  [ui/README.md](ui/README.md#usb-drive)). The PC gets its answer to an eject at once and the phone
  saves afterwards, with progress; a PC gives up on a command after 30 to 60 s, and 2 MB from RAM
  takes longer. What such a save loses can no longer be reported to the PC, so the phone shows it. While
  one disk is saved the others go on, except that a synchronize has to wait.
- Disconnect on the phone, Cancel during the listing and an eject of every disk end the connection
  until the cable is out and in again. Sync now detaches, saves and attaches: a FAT host has no other
  way to learn of changes. Both first wait until the PC has not written for 1.5 s. What the PC still
  holds in its own cache is not known to the phone: eject there first.
- A switch-off or restart ends the connection and waits up to three minutes for the save.
- Build the views after the host configures the device, in a thread below the UI and only once
  the phone has started. Answer the host meanwhile: these disks report "becoming ready". Make each
  view larger than its volume, since clusters round up thousands of small files, and mark the
  surplus clusters bad so the host sees the volume's own free space. Write its folders directly:
  FatFs searches a folder again for every new file. Every file gets a long name and a counted
  short name (`~000001A`).
  Free space is approximate and 128 KiB less than the volume's. Replacing several
  files is not atomic. Eject before unplugging so the PC flushes its own
  writes and can report errors. Reformatting these virtual disks is unsupported.

## D-next. Choices made while fixing the 2026-12-22 review (proposed)

*2026-12-22. The review's fixes needed these; none was put to the owner before.*

- **Telephony:** an incoming SMS is refused only when it is malformed or can't be stored.
  `both.cfg` is replaced only when it is a cut-off beginning of the default.
- **Java:** record stores are append-only and compacted once replaced bytes exceed the live ones by
  32 KiB. An older FW89 doesn't find the new `.dbe` names. A silent sound ends after its length, or
  1 s. `serviceRepaints()` waits up to 500 ms. A native path has at most 255 bytes.
- **Audio:** a track set up for the wrong output rate is set up again with a seek. A stream that
  can't seek loses up to about 2 s.
- **sieffs on SGOLD:** a writable mount repairs what one interrupted operation explains. After a cut
  in a truncation the old file comes back.
- **Data volumes:** at most one untagged block per volume is formatted, and only inside the stock's
  partition table. A CFI error during a repair stops all writes until a restart, and that start
  offers no erase.
- **EEPROM:** interrupted moves are finished without the scratch block, or fail with NOSPC.
- **Charging:** a charger waiting for a 40 to 45 °C battery counts as no charger. A restart with the
  cable in returns to normal mode.
- **OBEX:** an upload that gives its length is written beside the old file.
- **Player and video:** the list is queued around the chosen song. An open list goes empty and
  refills on a rescan. Sound starts alone when the picture is late. A scan that runs out of memory
  keeps the old library.
- **UI:** a ringing call is in front of every system dialog, the empty-battery countdown included. A
  settings file that can't be read is kept, and changes are refused until a restart. A move between
  drives deletes only what it copied. A damaged calendar or T9 file is set aside.
- **SDK:** `fw89_device_info` never grows within a version; the build refuses an unversioned change.
  A program's region is at most 256 MiB and a package member's name at most 95 bytes. The app store
  waits up to 30 s for threads a program left.

## D-next. Errors stay until OK

*2026-12-23, the owner: "Display errors as pop ups that need to be closed with OK using
center/right soft key, unless they are unimportant."*

- `fw89_error()` (SDK 0.69) shows a dialog in the system layer, not on a screen: many failures
  arrive as their screen or app closes. The rules are in
  [ui/README.md](ui/README.md#conventions), "Errors", with what stays a toast.
- It is a call of its own, not `fw89_toast` with a warning icon, so each caller says whether the
  user may miss the message.
- The apps' own message dialogs with only *OK* have it on the right softkey, and the centre key
  presses it.
