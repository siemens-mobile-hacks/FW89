# Hardware bring-up checklist

The plan the owner follows to try FW89 on the real EL71 and S75 (task T7.4). Only the owner touches
the phones ([../AGENTS.md](../AGENTS.md), "Flash safety"). It follows the owner's rules:

- D3: emulator first, real phones rarely, the bootcore is never written.
- D38: "I don't want to break my phones"; RAM boot first, "preferably not flashing the full flash";
  if a flash write is ever needed, with the web-tools flasher, not flasher89 ("beta"); "if
  anything is risky I would rather not do it".
- D42, D46, D47: what the first runs found and what changed because of them.

**The main path is RAM boot.** The phone's boot ROM loads the bsp's preloader over the serial
cable, the preloader loads an FW89 payload into SDRAM, and FW89 runs from there. Payloads are
linked at 0xA8000000 (`tools/fw89.py build --ram`) and write the phone's own FFS volumes
(`/data`, `/cache`, `/config`) and nothing else of the flash (D38 amended 2026-12-11):
`tools/ramboot/check_flash_writes.py` fails the build otherwise. Taking the battery out returns the
phone to its stock firmware, with the files FW89 wrote still there: **take a fullflash backup
before the first RAM boot that writes.** [ramboot.md](ramboot.md) has the build options, the
layers that keep the rest of the flash unwritten ("Writing the FFS") and the PMIC allow-list; this document is the procedure, the status and
what to watch. Writing FW89 into the firmware slot is a separate, later stage that needs the
owner's explicit go: it is written here as a plan with its prerequisites, not as a recommendation.

Serial lines quoted below are cited as `file:line` of the code that prints them (main at
e593c6e), so a reader can check they are still true. `<…>` marks a value that varies.

## Status (2026-12-07)

Dates are the run dates from [decisions.md](decisions.md) and the run records
([hw/s75-hardware-run-1.md](hw/s75-hardware-run-1.md),
[hw/el71-hardware-run-1.md](hw/el71-hardware-run-1.md)). D38 planned the S75 first with the EL71
on stock until the S75 passed every stage; the owner ran the EL71 alongside it on 2026-12-06, one
phone on the cable at a time.

| Stage | S75 (SW v47, ST PMIC 0x25, FT232R) | EL71 (SW v45, Dialog PMIC 0x85, PL2303) |
|---|---|---|
| [A. Backups](#a-backups) | the owner's S75 v47 backup exists; a second read and the comparison aren't recorded: **pending** | **pending**: confirm that a backup of this phone exists (FW89's EL71v45 reference fullflash isn't necessarily this phone's) |
| [B. bsp chip_id](#b-the-bsps-chip_id) | **done** 2026-12-06 (D42): SCU_CHIPID 1B10, not secure | **done** 2026-12-06 (D47): SCU_CHIPID 1B11, r17 without secure boot |
| [C. Bare payload](#c-fw89-bare-metal) | **done** 2026-12-06 (D42): SDRAM OK, HB 1–29. The self-ending after HB 20 (D47): **pending** | **done** 2026-12-06 (D47): SDRAM OK, HB 1–16 and on. The self-ending: **pending** |
| [D1. Start](#d1-start) | **done** 2026-12-06 (D42, runs 1–7): services up to the UI | **done** 2026-12-06 (D47, run 3): UI on the screen |
| [D2. Tick and time](#d2-tick-and-time) | **pending** (the H1 fix, D47) | 4× fast found 2026-12-06 (run 4), fixed by H1 (D47, 2026-12-07); re-check **pending** |
| [D3. Display and backlight](#d3-display-and-backlight) | flash LED lit with the backlight 2026-12-06 (run 6): display off in RAM boot since; now gated by [W](#w-s75-the-w2182-steps) | **done** 2026-12-06 (run 3) at level 1; levels, panel sleep, `display-test`: **pending** |
| [D4. Keys](#d4-keys-and-the-el71-slider) | **pending** | **pending** (slider levels unknown) |
| [D5. Battery](#d5-battery-against-a-multimeter) | calibration read 2026-12-06; multimeter: **pending** | calibration read 2026-12-06; multimeter: **pending** |
| [D6. Card](#d6-memory-card-read-only) | **done** 2026-12-06 (runs 6, 7; D44): RS-MMC mounted read-only, Cyrillic names listed; CRC against the PC: **pending** | **pending** (card detect polarity) |
| [D7. Sound](#d7-sound) | silent 2026-12-06 (run 7): I2S passes the W2182; after [W](#w-s75-the-w2182-steps) | **done** 2026-12-06 (run 3): tone at step 2 from the speaker |
| [D8. Music](#d8-music) | silent (as D7) | MP3 played 2026-12-06 (run 4, no underruns); Now playing after the clock fix: **pending** |
| [D9. Switch-off](#d9-switch-off) | **pending** | switched off 2026-12-06 (run 3); turn-off reason at the next start: **pending** |
| [D10. Watchdog hang](#d10-watchdog-hang) | **pending** | **pending** |
| [D11. RTC across sessions](#d11-rtc-across-sessions) | **pending** | **pending** |
| [D12. Headset](#d12-headset-el71) | not in v1 on the S75 (no traced route, D11) | **pending** |
| [D13. GSM receive](#d13-gsm-receive-el71-first) | after the EL71 | **pending** (receive only: since 2026-12-18 needs `fw89 radio tx off` first, D38) |
| [W1. W2182 probe](#w1-the-probe) | **pending** (T3.2c, D46) | – |
| [W2. Gated display](#w2-full-fw89-with-the-boost-gate) | **pending**, only after W1 says "held off" | – |
| [Optional steps](#optional-steps-risk-class-some) | not planned | not planned |
| [Flash stage](#o4-flash-stage-plan) | not planned; prerequisites open | not planned; prerequisites open |

## Rules for every session

**Risk classes (D38).** Every step is labelled with its worst case:

- ***none***: take the battery out (or let the phone switch itself off) and it is exactly as
  before. Reads, UART boot, and RAM-booted FW89 doing only what the stock firmware does (its PMIC
  writes and levels). The main checklist has only these. The memory card is the exception: FW89
  writes it as the stock firmware does ([O2](#o2-card-writes), D38 amended 2026-12-10).
- ***some***: anything else: a flash write, charging, a PMIC write or level the stock doesn't
  use. These are in [Optional steps](#optional-steps-risk-class-some), each with its risk,
  and happen only if the owner asks after reading them.

**What can still go wrong in a *none* step,** and how to notice it:

| What | How it shows | What to do |
|---|---|---|
| Cable or adapter fault, loose plug | `boot.sh` stops with a timeout; garbled console; a single garbage byte (S75 run 2) | battery out or wait for the switch-off; reseat; 115200 |
| Lost speed switch ([uart-boot.md](hw/uart-boot.md) fact 17) | `Timeout, preloader is not responding.` right after `CPU detected` | nothing ran; the preloader stops serving the PMIC watchdog, so the phone switches itself off within seconds; retry, or 115200 |
| Battery moved in its contacts | the phone dies mid-run; the next start shows an undervoltage bit in `last turn-off` | re-seat; note it |
| A light that shouldn't be on (the S75's camera flash LED in run 6) | light on the back | **battery out at once** (a flash LED left on heats up); report |
| The wrong port, or ModemManager holding it | `Waiting for BootROM...` and nothing more | the kit's `check` step catches both |
| Loud sound | – | sessions start at volume step 2; never raise it while holding the phone to the ear |

**Every session:**

1. Charger unplugged (D38). One phone on the cable; the other stays on stock as a reference.
2. Battery charged. The card stays in the phone as it is: RAM-boot images mount it read/write,
   as a flash image does ([O2](#o2-card-writes)); back it up on the PC if its files matter.
3. Never: `fw89 time set` or a clock change in the UI (it would change the RTC); flasher89; a full fullflash write; "Write Memory" in the web-tools flasher outside the
   [flash stage](#o4-flash-stage-plan).
4. Keep the whole console log. Note the `last turn-off` value of every FW89 start: it tells how
   the previous session ended.
5. End without a battery pull where possible ([Ending a session](#ending-a-session-and-hangs)).
   On the EL71 the battery is hard to take out, so each new EL71 step runs only after the same
   kind of ending has been seen to work on it.

## Stop conditions

Stop the session, end it ([below](#ending-a-session-and-hangs); battery out if needed) and report,
for any of:

- any light from a camera flash LED or the EL71's slider LED;
- heat at the battery or the back of the phone, or a smell;
- a battery reading from `fw89 power-info` more than about 100 mV away from a multimeter at the
  battery contacts;
- a `pmic: refused …` line other than the expected ones listed under
  [PMIC writes per stage](#pmic-writes-per-stage);
- a reset loop (the phone restarting by itself again and again). RAM boot can't make one: the
  PMIC watchdog switches off rather than resets ([hw/watchdog.md](hw/watchdog.md), "Not a reset"),
  and the preloader disables the SCU watchdog (uart-boot.md fact 7). In the flash stage one that
  the boot ROM path doesn't stop is a stop condition;
- `EBL code is denied by bootloader.`: a secure-boot chip refused the unsigned preloader; nothing
  ran. FW89 has no signed path and won't forge one (uart-boot.md facts 3, 4).

A white, black or garbled screen, a silent speaker or a failed feature is **not** a stop
condition: note it and go on with the next feature or end the session.

## The kit

The owner's kit is a folder outside git, one per phone, with:

- a copy of the bsp's `boot.sh` with its host (`node` 20.11 or newer). For an FT232R cable this
  copy carries the 20 ms pause after `drain()` in `Preloader89.setSpeed()` that makes speed
  switches reliable ([uart-boot.md](hw/uart-boot.md) facts 17, 18); with an unmodified bsp use
  115200;
- the payloads and a `SHA256SUMS` file;
- a helper script whose `check` step finds `node`, checks that the port exists and is readable
  and writable (group `uucp` on the owner's PC), warns about ModemManager, and checks the payload
  hashes; each other step runs `check` and then `boot.sh -d PORT --speed RATE PAYLOAD`.

| Payload | Built with | Rate | Step |
|---|---|---|---|
| `chip_id.bin` | `cmake -S third_party/bsp/examples/chip_id -B tmp/chip_id -DBOARD=siemens-<board>` and `cmake --build tmp/chip_id` (once: `git -C third_party/bsp submodule update --init third_party/printf`) | 115200 | [B](#b-the-bsps-chip_id) |
| `fw89-bare.bin` | `python3 tools/fw89.py build --board <board> --config bare --ram` → `build/<board>-ram/fw89-bare.bin` | 115200 | [C](#c-fw89-bare-metal) |
| `fw89-<board>-debug.bin` | `python3 tools/fw89.py build --board <board> --ram --debug` → `build/<board>-ram-debug/fw89-<board>.bin` | EL71 1625000 (PL2303), S75 921600 (FT232R with the pause) | [D](#d-full-fw89-feature-by-feature), [W2](#w2-full-fw89-with-the-boost-gate) |
| `w2182-probe.bin` (S75) | `os/bare/build.sh --ram s75 haltest test/hal/suites/w2182.c` → `build/s75-ram/haltest.bin` | 115200 | [W1](#w1-the-probe) |

Each kit notes the commit it was built from. After copying the payloads out, delete `build/` and
`tmp/chip_id` if disk space is short. Console after the load: stop `boot.sh` with Ctrl-C once
`fw89_main: ui …` is printed, then `picocom --baud RATE --noreset PORT` at the load's rate (the
console keeps the rate `boot.sh --speed` set). If a rate fails, 115200 always works (no speed
switch).

**Cables.** EL71: PL2303 at 1,625,000 baud worked (D47); the bsp's default rate is exact for the
phone (26 MHz / 16) but only some PL2303 chips can make it. S75: FT232R; 115200 always, 460800,
614400 and 921600 with the host pause, 1228800 not usable; the FT232R can't make 1,625,000 at all
([uart-boot.md](hw/uart-boot.md) facts 15–18).

## Entering UART boot

The same for every payload, both phones, risk *none*:

1. Phone switched off, charger unplugged, cable in the phone and the PC.
2. Run the kit step (or `boot.sh` directly). It prints `Waiting for BootROM...`
   (`third_party/bsp/host/src/boot.ts:85`) and toggles DTR.
3. Press the red key briefly (don't hold it). The boot ROM answers the host instead of starting
   the stock firmware.
4. Expected host lines (`boot.ts:88, 89, 99, 102, 67`):

   ```
   Connected via BSL
   CPU detected: PMB8876
   Preloader ready
   Loading payload: <path> [siemens-<board>] -> 0xB0000000 (<bytes> bytes)
   <------- cut here -------
   ```

   Everything after `cut here` is the phone's own output.
5. If nothing follows `Waiting for BootROM...`: the key press came too early or too late, the
   wrong port, or the cable isn't seated. If the stock firmware started instead, switch it off
   with the red key as usual and try again.

## A. Backups

**Risk *none*** (reads only). **Tool:** the owner's web-tools flasher (`/workspace/web-tools`,
page Flasher). Never flasher89 (D38).

**Driver.** The flasher's built-in drivers (`vklay-loaders/manifest.json`) have none for the
SGOLD2 phones (x75, x85). sieflasher's `tests/loaders/emulator.vkd` reaches the emulated EL71 and
S75 through the boot ROM with the bsp's unsigned `chaos_x85` (EL71) and `pv_boot_x85` (S75)
loaders, the same boot ROM path as `boot.sh`. The owner chooses the driver for the real phones and
loads it with **Custom .vkd**. For backups any driver that reads works; for the flash stage it also
has to mark the kept regions ([O4](#o4-flash-stage-plan)).

**Steps** (per phone):

1. **1. Connect to phone:** Driver, Phone model, Baudrate (the fastest the cable passes: see
   [The kit](#the-kit)), **Connect**, then a short press of the red key as in
   [Entering UART boot](#entering-uart-boot). The page shows the flash info.
2. **2. Phone memory:** From Address `0`, Size `4000000` (64 MiB on both phones), **Read Memory**.
3. **3. Buffer of the program:** **Save File ...** (the name ends in `_From_00`).
4. Read the whole flash again (step 2), then **Compare with file ...** and pick the first file.
   Expected: "The dumps are identical (64 MiB compared)." Otherwise read a third time and keep
   the two that agree; if none agree, stop: the cable or the loader is unreliable.
5. Compare the new file the same way with every dump of that phone the owner already has. The
   kept regions (below) must be identical; other regions differ where the stock firmware wrote
   its file system since.
6. Cut the kept regions out of the backup into their own files (any hex tool, or a later
   [region-file command](#region-files-for-the-flasher)):

   | Phone | BCORE | EELITE | EEFULL |
   |---|---|---|---|
   | EL71 | 0x0000000, 0x40000 | 0x0040000, 0x40000 | 0x3F40000, 0x80000 |
   | S75 | 0x0000000, 0x40000 | 0x0040000, 0x20000 | 0x3FA0000, 0x40000 |

   (flash offsets and sizes from `boards/el71.toml`, `boards/s75.toml`).
7. Keep two copies of every backup on different media.

**Never** press **Write Memory** in this stage. The backups hold the phone's identity (IMEI, the
keys bound to the flash chip, [research/flash-and-boot.md](research/flash-and-boot.md), "What the
stock firmware binds to the phone"): they stay private, are never committed, and one phone's
backup is never written to another phone.

## B. The bsp's chip_id

**Risk *none*.** Proves the cable and the boot ROM path with no FW89 code (D38). `chip_id` prints
two registers and serves the PMIC watchdog, nothing else.

- **Load:** `boot.sh -d PORT --speed 115200 chip_id.bin`.
- **Expected** (`third_party/bsp/examples/chip_id/main.c:7-8`): `SCU_MANID=1823` and
  `SCU_CHIPID=1B1x`. The low byte is the chip revision: 1B10 on the owner's S75 (the emulator's
  value), 1B11 on the owner's EL71, an r17 part whose boot ROM still took the unsigned preloader
  ([uart-boot.md](hw/uart-boot.md) facts 14, 19).
- **Ending:** battery out, or wait; chip_id serves the watchdog until then.

## C. FW89 bare-metal

**Risk *none*.** FW89's first light: its own boot code, the clock switch to 104 MHz and an SDRAM
test, with no PMIC register write at all (only the PM_WADOG pin).

- **Load:** `boot.sh -d PORT --speed 115200 fw89-bare.bin`.
- **Expected:**

  ```
  FW89 <git id> board=<el71|s75> hwid=<408|400> cpu=104 sdram=16 ram-boot (flash read-only)
  SDRAM OK 15
  HB 1
  …
  HB 20
  PM_WADOG: no longer served, the PMIC switches the phone off within about 3 s
  ```

  Banner `os/bare/main.c:55-69`, `SDRAM OK` `:133`, `HB` `:144`, the last line `:150`; 20 is
  `FW89_BARE_HEARTBEATS`' default (`os/bare/build.sh:86`). Heartbeats come once a second
  (STM-timed). After the last line the phone switches itself off: it stays off until the red key
  is pressed ([ramboot.md](ramboot.md), "Ending a session").
- **Check the ending:** load full FW89 ([D1](#d1-start)) as the next start, before the stock
  firmware runs: its `pmic: id …, last turn-off 0x02 watchdog-max` (bit 1,
  [hw/pmic.md](hw/pmic.md) fact 20) confirms that the PMIC switched off on its watchdog. Not yet
  seen on hardware on either phone; needed before relying on it on the EL71.
- **Failure:** `SDRAM FAIL addr=<a> wrote=<w> read=<r>` (`os/bare/main.c:104`). The payload then
  serves the PMIC watchdog for ever (`os/bare/main.c:129-132`): the phone stays on, so this case
  needs the battery out (EL71 too). Report the line. Nothing after `cut here`: the payload didn't
  start; the PMIC switches off within seconds.

## D. Full FW89, feature by feature

**Risk *none*** for every step D1–D13: RAM-boot debug build, the radio receiving only, PMIC writes from the stock-only
allow-list, lowest backlight and volume at start, `/data` in RAM (empty at every
start). One feature per session where possible; end each session as in
[Ending a session](#ending-a-session-and-hangs).

### D1. Start

- **Load:** `boot.sh -d PORT --speed <rate> fw89-<board>-debug.bin` (S75 load about 30 s at
  921600; EL71 about 44 s at 921600, longer at 115200, [ramboot.md](ramboot.md) "Load times").
- **Expected,** in about this order (lines logged through syslog can arrive a little out of
  order):

  | Line | Printed by |
  |---|---|
  | `FW89 <git id> board=<b> hwid=<n> cpu=104 os=nuttx ram-boot (flash read-only)` | `os/nuttx/arch/pmb887x/pmb887x_start.c:64-76` |
  | `tick: GPTU0 <hz> Hz against the STM` | `os/nuttx/arch/pmb887x/pmb887x_timer.c:97` |
  | `pmic: id 0x<id> (<Dialog\|ST> model <m> revision <r>, type <t>), last turn-off 0x<bits> <reason>` | `platform/pmic/pmic_info.c:48-51` |
  | `pmic: SUPPLY_CONTROL_1 0x<before>, now 0x<value> as the stock` (not on an EL71 whose PMIC is type 2–5 or unknown: its stock doesn't write it, [hw/pmic.md](hw/pmic.md) fact 25) | `platform/pmic/pmic_info.c:53-59` |
  | `charger: none at start, start reason <reason>` | `platform/power/charger.c:100` |
  | `power: battery calibration v1 gain <g> offset <o>` | `platform/power/power.c:37` |
  | `data: /data /cache /config the phone's FFS, READ-WRITE: FW89 writes the phone's flash` | `os/nuttx/boards/pmb887x/src/fw89_data.c:208` |
  | `fw89_main: start board=<b> build=debug` | `services/init/src/fw89_main.c:168` |
  | `storaged: …` (see [D6](#d6-memory-card-read-only)) | `services/storaged/src/storaged.c:65-93` |
  | `fw89_main: bus OK`, `fw89_main: powerd 0` | `fw89_main.c:172, 175` |
  | `tick: 100 ticks in <n> GPTU0 interrupts` (1 s after start) | `pmb887x_timer.c:61` |
  | S75 only: `w2182: …` (see [W2](#w2-full-fw89-with-the-boost-gate)) | `hal/src/dif/w2182.c:29, 34, 38` |
  | EL71: `display: jbt6k71 240x320`, after `display: jbt6k71 id 0x0000, expected 0x7114` as in run 3 if the id read still fails | `platform/display/display.c:115, 121` |
  | `wdt: ui registered, 20000 ms` | `platform/watchdog/watchdog.c:35` |
  | S75 v47 only: `dsp: stream found at 0xa0cbe718, not 0xa0cbf584, in <ms> ms` | `platform/dsp/manager.c:167` |
  | `dsp: booted mask 0x0801 stream 14752 bytes sha256 c7e5cd6a in <us> us` | `manager.c:256` |
  | `fw89_main: dsp 0`, `audiod 0`, `mediad 0` | `fw89_main.c:143, 122, 137` |
  | `fw89_main: ui 0` (S75 without the W2182: `ui -19`) | `fw89_main.c:194` |

- **Values seen so far:** S75 `pmic: id 0x25 (ST model 5 revision 4)` (type 3), calibration gain
  2987 offset 6419; EL71 `pmic: id 0x85 (Dialog model 5 revision 0)` (type 2), gain 2904 offset
  6218. The EL71's
  id mismatch line is harmless: the stock never reads the panel and FW89 only logs it
  ([hw/el71-hardware-run-1.md](hw/el71-hardware-run-1.md), "Explanations").
- **Note, not a failure:** `pmic: id … type 15 unknown, as the stock` is a part the stock firmware
  doesn't know either; FW89 then writes that type's stock values, as the stock does
  ([hw/pmic.md](hw/pmic.md) fact 35). Note the identification in the report.
- **Failure lines:** `pmic: refused 0x<reg> (the PMIC's identification wasn't read)`
  (`hal/src/i2c/i2c.c`, the PMIC didn't answer at start: FW89 then writes no PMIC register);
  `dsp: refused: …`
  (`manager.c:144`); `fw89_main: bus FAIL <step> <err>` (`fw89_main.c:77`); `dif: DMA timeout:
  …` (two lines, `hal/src/dif/dif.c:398, 405`). Note the line and end the session.

### D2. Tick and time

Checks H1's fix (D47; [hw/timers.md](hw/timers.md) facts 9–11). Use kit step `fw89` on both phones.

1. Note both `tick:` lines of D1. 104,000,000 Hz with about 100 interrupts means GPTU0 counts
   104 MHz; about 26,000,000 Hz with about 410 interrupts means the 16-bit reload (fact 11). The
   emulator gives 26,000,500 Hz and 100. `tick: GPTU0 not measurable against the STM, assuming
   <hz> Hz` (`pmb887x_timer.c:93`) means the measurement failed: report it.
2. `fw89 time` → `time: now=<s> rtc=<s> state=<state>` (`services/init/src/power_cmd.c:112`).
   Wait one minute by a watch, then `fw89 time` again: `now` and `rtc` must both advance by about
   60.
3. EL71: open Now playing on a sample song: it must open without the freeze of run 4 (mediad's
   3 s timeout ran 4× short then).

### D3. Display and backlight

**EL71** (done at level 1 in run 3). The S75 waits for [W2](#w2-full-fw89-with-the-boost-gate).

1. `fw89 display-test`: `display-test: panel <name> <w>x<h> id 0x<id> … detected …`
   (`services/init/src/display_test.c:169`), `display-test: backlight on level 1` (`:88`), the
   test patterns (`:185`), `display-test: full-screen update avg <us> us …` (`:152`; the emulator
   gives about 15 ms), then `backlight off`, `sleep in`, `sleep out`, `done` (`:195-207`).
2. Watch: the patterns look right (no shifted or swapped colours); the screen goes dark at
   `backlight off` and the picture comes back after `sleep out`. FW89's panel sleep sequence isn't
   the stock's ([hw/display.md](hw/display.md)), so a panel that stays blank after `sleep out` is
   the expected kind of failure: note it.
3. Brightness 1 to 5 in Settings: level 5 is PWM 0x40, the stock's own maximum (allow-listed).
   Watch the slider LED and the camera flash: both must stay dark at every level (GPIO 63, 112,
   17 at the stock's rest state before the boost, [hw/board-el71.md](hw/board-el71.md) facts 63,
   64).
4. Backlight timeout: dims to level 1 after 30 s, off 5 s later; a key lights it again (D45).

### D4. Keys and the EL71 slider

1. `fw89 key-log`, then press every key once, END for 1.5 s and one key for about a second.
   Lines: `key-log: <ms> <type> <key> <role>` and `key-log: <ms> repeat <key> <role> <n>`
   (`services/init/src/key_log.c:51-56`). The EL71 prints the bsp's names: `MUSIC` for the DIRECT
   LINE key, `PTT` for the play/pause side key ([emu-gaps/2026-12-06-el71-board-names.md](emu-gaps/README.md#fixed-upstream)).
   Check each role against the printed key labels (D20, D27).
2. EL71 slider, with the log on: open it, then close it. Each move prints
   `key-log: <ms> slider <xx>` (`key_log.c:48`), the raw levels of pins 99 and 39. The emulator
   always shows `slider=02`. Note which value means open and which closed ([hw/keypad.md](hw/keypad.md)
   fact 15); D27 and D49 wait for this.
3. `fw89 key-log` again switches it off (`key-log: off`, `key_log.c:75`).

### D5. Battery against a multimeter

1. Multimeter on the battery's contacts (or a voltage the owner can reach safely), phone on.
2. `fw89 power-info` → `power-info: battery mv=<mv> nominal=<mv> normal=0x<raw> inverted=0x<raw>
   calibrated=1` (`power_cmd.c:70`) and `power-info: calibration found=1 …` (`:78`). `mv` within
   about 30 mV of the multimeter is good; more than 100 mV off is a [stop condition](#stop-conditions).
3. Again after 10 and 30 minutes of use: the reading must fall with the multimeter's.
4. `fw89 powerd status` shows the gauge's percent; low-battery alerts (≤10 %) are seen only on a
   long discharge, which is fine to let happen (no charging is involved).

### D6. Memory card (read-only)

With the card in the phone as it is ([ramboot.md](ramboot.md), "Reading the S75's RS-MMC card",
has the full S75 procedure).

- **Expected** (`storaged.c:79, 93`): `storaged: card <blocks> blocks <n> MiB <sd|sdhc|mmc|mmchc>
  clock <hz> cid <mid> <name> <rev> (cd <high|low>)` and `storaged: mounted /card` (until
  2026-12-10 RAM boot printed `mounted /card read-only`, D38 amended).
  Without a card `storaged: no card answered (cd <level>)` (`:65`).
- Then `fw89 card info` (`services/init/src/card_cmd.c:83`), `fw89 fs ls /card`,
  `fw89 card sum /card/<file>` (`card_cmd.c:112`: its CRC-32 must equal the PC's) and
  `fw89 card raw 2048` (`card_cmd.c:196`: note the KiB/s; the emulator's card has no access time).
- **EL71:** the card detect level is part of the check: `cd high` with a card in (EL71 active-high
  while the card is powered, `boards/el71.toml` `[card]`), `cd low` without. A different level is a
  finding, not a failure: presence is decided by probing the card (D25).
- **Failure lines** (`storaged.c:69`): `card unusable -110` (the card stayed busy in CMD1 for 1 s),
  `-124` (no 2.8–3.0 V card), `-5`, `mount failed`. None changes the card.

### D7. Sound

**EL71** (done in run 3). The S75 is silent until the W2182 is set up ([hw/board-s75.md](hw/board-s75.md)
facts 48, 49).

1. Phone on the table, not at the ear. `fw89 tone 1000 2` → `tone: start freq=1000 …
   volume=<step> output=<out>` and `tone: done blocks=<n> underruns=0 silence=6`
   (`services/init/src/dsp_cmd.c:101, 136`). The tone is heard at step 2.
2. Volume up one step at a time in the UI while something plays; the top step is the stock's
   maximum (allow-listed).
3. At the end `fw89 poweroff` prints `dsp: PW_DOWN refused (-5, D:7CA6 = 0xffff), clock gated
   instead` (`platform/dsp/manager.c:290`): expected, as in the emulator.

### D8. Music

Use the standard `fw89` payload and play tracks from the phone or card in Music. During playback
`fw89 audio stats` (`services/init/src/audio_cmd.c:53`): `underruns=0`; `decode_us` against the
song's length gives the CPU share (EL71 run 4: about 41 %, measured with the fast tick). On the
S75 the card's MP3s play silently until the W2182 works.

### D9. Switch-off

1. `fw89 poweroff` → `poweroff: sync` (`power_cmd.c:93`), `power: off` (`platform/power/power.c:76`),
   then the phone switches off within a few seconds.
   - EL71: the stock request POWER = 0x14 (allow-listed for the EL71).
   - S75: `pmic: refused 0x0e = 0x14 (not a stock write)` (`hal/src/i2c/i2c.c:187`) is expected:
     the stock S75 never writes POWER, so the 112.5 ms watchdog loop switches it off, as on the
     stock ([hw/pmic.md](hw/pmic.md) fact 14).
2. If it doesn't switch off within 5 s: battery out (S75), report.
3. Next start (a full FW89 load, before the stock runs): `last turn-off` says which path acted:
   bit 3 (0x08, `by-register`) means the PMIC took the POWEROFF request; bit 2 (0x04,
   `watchdog-min`) means the watchdog loop did ([hw/pmic.md](hw/pmic.md) "Switching off", fact
   20). Answers pmic.md's first open question.
4. The same from the UI: hold the red key on the idle screen, confirm Switch off.

### D10. Watchdog hang

Checks FW89's watchdog policy ([hw/watchdog.md](hw/watchdog.md), "FW89's policy"): a hung client
makes the PMIC switch the phone off, as on a stock hang.

1. `fw89 wdt-hang 1000` → `wdt-hang: registered <id> timeout=1000` (`power_cmd.c:124`), then
   `wdt: wdt-hang missed its heartbeat for <ms> ms, switching off`
   (`platform/watchdog/watchdog.c:67`).
2. The `wdt:` line comes about a second after the command; FW89 stops serving the PMIC watchdog
   at once, and the phone switches off within the PMIC's maximum window, about 3 s.
3. Next start: `last turn-off 0x02 watchdog-max`.

### D11. RTC across sessions

FW89 never writes the clock at start (D34). Compare `fw89 time`'s `rtc` with the stock firmware's
clock: run FW89, note `rtc` and the wall time; switch off; start the stock firmware and read its
clock; next FW89 session, `rtc` again. The RTC must keep counting across sessions with the battery
in (the emulator reseeds it at every reset, so this is untested there). After a battery pull the
RTC loses the time; FW89 then shows 2026-12-06 and `state=` reports it.

### D12. Headset (EL71)

The headset and the serial cable share the IO connector, so this runs without a console.

1. Load the debug payload, wait for the UI, unplug the cable, plug the headset in.
2. Hold the play/pause side key: debug builds play a 440 Hz tone for 3 s on the headset (D29,
   `services/init/src/dsp_cmd.c:197`); then play a
   sample from Music. Unplugging the headset pauses playback (D39).
3. End from the UI (hold the red key).

### D13. GSM receive (EL71 first)

The owner's "let's also build EL71 with GSM on" (D38 amended 2026-12-10). The first time FW89's
radio runs on a phone. **Risk *none*:** the receiver only. RAM-boot images never transmit and never
write the SIM ([ramboot.md](ramboot.md), "SIM and radio": transmitting is the owner's switch, D38;
the transmit power is the phone's own calibration since G6, [hw/gsm-l1-calibration.md](hw/gsm-l1-calibration.md) facts 27–38), so
neither the network nor the SIM learns of the session; the radio's PMIC writes are the stock's own
four values. The radio is on in every RAM-boot session from now on, D1–D12 included; this step is
where it is watched. No calls, not even emergency calls, in RAM boot.

1. The phone's own SIM in, as it is with the stock firmware; the owner's normal network in range
   (best near a window). Load the EL71 debug payload as in [D1](#d1-start). Every image
   transmits by default since 2026-12-18 (D38): for this receive-only step type `fw89 radio tx
   off` and `fw89 restart` first (the setting is kept on `/data`; `fw89 radio tx on` takes it
   back), and check the start says `telephony: transmit off`.
2. If the SIM has a PIN, the Enter PIN dialog comes up: type it as on the stock (a wrong PIN costs
   a try there too; stop after one wrong try).
3. **Expected,** in about this order, within a minute or two of `fw89_main: ui 0`:

   | Line | Meaning | Printed by |
   |---|---|---|
   | `telephony: l1 start 0` | layer 1 up: rails on, TPU, DSP | `services/telephony/src/l1.c:976` |
   | `telephony: wrote /data/fw89var/telephony/both.cfg` | the receive-only configuration (in RAM) | `services/telephony/src/telephony.c:258` |
   | `telephony: start both 0` | the Osmocom stack started | `telephony.c:284` |
   | `sim: up, ATR 3b ..., first byte <n> us, direct, <n> clocks/ETU ...` | the card answered its reset ([hw/sim.md](hw/sim.md)) | `platform/sim/card.c` |
   | `sim: no ATR (-110) after 3 attempts, STAT 0x.. RIS 0x.., parity <n>` | no card, or it didn't answer: the stack goes on without it (limited service) and tries again every 60 s | `platform/sim/card.c` |
   | `telephony: pin required - signal 0`, then `telephony: pin ok (0 tries)` | only with a PIN | `services/telephony/src/status.c:80, 70` |
   | `... Done reading SIM card (IMSI=<imsi> ...)` | the SIM was read | Osmocom `layer23/src/common/subscriber.c` |
   | `telephony: searching - signal 0` | looking for the network | `status.c:80` |
   | `telephony: fbsb <arfcn> ... try=<n> gain=<hex> start=<n> q=<n> f=<n> ... outcome=0` | a cell's FCCH and SCH found (debug lines, one per try; `gain` the receive gain state of the search, from the phone's own calibration, `q` and `f` the FCCH's quality and frequency words); the tries of at most one search a minute that found a cell, and of one a minute that began a sweep and found nothing | `l1.c` |
   | `telephony: pm scan <n> channels=<n> rxlev min=<n> max=<n> top <arfcn>/<rxlev> ... scans=<k>` | the power scans (debug builds): the first at once, then at most one line a minute for the `<k>` scans since the last, with their levels and strongest channels; all near the minimum means no signal reaches the receiver | `l1.c` |
   | `telephony: fbsb sweep <n> searches=<n> found=<n> notfound=<n> badsch=<n> timeout=<n> arfcns=<a>..<b> sweeps=<k>` | the sweeps of the cell search (debug builds), at most one line a minute: what the searches of the `<k>` sweeps since the last line ended in | `l1.c` |
   | `telephony: unregistered <network> signal <1-4>` | **cell found**, its system information read, camped without registering | `status.c:80` |
   | `telephony: l1 receive only: request 4 refused` | the GPRS attach's access burst, refused by layer 1: expected | `l1.c:449` |
   | `sim: refused INS 0x<ins> (read-only, receive only)` | a SIM update refused (the location or the forbidden networks): expected, may not appear | `platform/gsm-l1/gsm_l1.c:178` |
   | `telephony: summary <s> heap ... pm=<n> fbsb=<n> ccch_mode=<n> dm_est=0 data_ind=<n>` | the counts at 1, 5 and 30 s: `data_ind` growing means the cell's blocks are received. Later counts: `fw89 telephony report` (`telephony: l1 requests ... rach=0 ... \| indications ... data_ind=<n>` and the rest of the report) | `telephony.c` |

   It never says `registered` (that needs a transmission). The status bar should show the
   network's name and signal bars, without service.
4. Leave it 5 minutes on the idle screen, then `fw89 radio off` → `telephony: radio off`
   (`l1.c:944`), `radio: off 0` (`services/init/src/debug_cmd.c:161`), `telephony: off - signal
   0`. Then `fw89 radio on` → `telephony: radio on 0` (`l1.c:963`), `radio: on 0`, and
   `telephony: unregistered <network> ...` again within about a minute.
5. `fw89 sim status` → `sim: status 0: <state> ...`: what the last start of the card found.
   `fw89 sim atr` starts the card again when it is not up (0.3 s without an answer) and hands one
   that answers to the stack: `sim: atr <0|-errno>: ...`. Neither writes the card.
6. End with `fw89 poweroff` ([D9](#d9-switch-off)).

**If anything looks wrong** (a `pmic: refused` line, a hang around `telephony:` lines, heat,
anything unexpected): `fw89 radio off` at once, then end the session. A `telephony: registered`
line can't come from a receive-only image: if it appears, `fw89 radio off`, end the session and
report it.

**Send back:** the whole console log from `boot.sh` to the switch-off; which network the stock
firmware shows on this phone at the same spot (name, bars); with no cell found after 2 minutes,
also the output of `fw89 radio`, and the last `telephony: fbsb`,
`telephony: fbsb sweep` and `telephony: pm scan` lines. The telephony report needs no command: a search that ends with no
cell, a failed location update or GPRS attach, a lost camp and a refused call, SMS or transmitter
each log it by themselves (`telephony: event ...`, `telephony: state ...`, then the report; the
first of each kind, then at most one every ten minutes). The report's `telephony: l1 rx calibration eelite afc=<hex>` line says the receive gains come
from the phone's own EELITE (else `nominal` with the block at fault); the frequency correction's
start value isn't from the calibration yet ([hw/gsm-l1-rf.md](hw/gsm-l1-rf.md) fact 23), so "no cell found" is a possible first result, and the log says why.

## W. S75: the W2182 steps

From D46 and D48's update ([hw/w2182.md](hw/w2182.md), "Hardware steps"). Both are risk *none*:
no flash code, PMIC writes only from the allow-list, W2182 register writes only the stock's eight
GPIO-block values. **Any light from the camera flash LED: battery out at once** and report.

### W1. The probe

- **Load:** `boot.sh -d PORT --speed 115200 w2182-probe.bin`. It never starts the backlight or its
  boost (no PMIC write at all), so the flash LED has no supply whatever the W2182 does.
- **Good result** (TAP output, `test/hal/suites/w2182.c:82, 104, 126`, `test/hal/tap.c:78`,
  `test/hal/main.c:54`):

  ```
  # power-up 0, id 0x574b1002
  ok <n> - w2182: id
  ok <n> - w2182: GPIO set-up
  # GPIO 0x41C = 0x02080000, 0x420 = 0x00060000      (any values with bit 19 set and bit 3 clear)
  ok <n> - w2182: flash held off
  # reg 0x… = 0x…                                     (38 lines)
  ok <n> - w2182: probe: every register read
  # hold-off 0: power-up 0, id 0x574b1002, GPIO set-up 0, 0x41C = …
  # result: PASS (0 failed)
  # PM_WADOG: no longer served, the PMIC switches the phone off
  ```

  (`ok <n> - <suite>: <name>` is `test/hal/tap.c:29`.)

  The phone switches itself off about 10 s after the result. **Copy all 38 `# reg` lines into the
  report:** they are the reset values the stock's set-up starts from.
- **Other results:** `not ok … GPIO set-up` with the read-back values (the chip ignores the GPIO
  block at this point: W2 then keeps the display off by itself, no need to run it);
  `# power-up -116, id 0x00000000` or `-19` with another id (the host bus doesn't work as set up);
  any other `not ok` (FW89's pin or MMICIF set-up differs from the stock's: a bug). Report the
  whole output in every case.

### W2. Full FW89 with the boost gate

Only after W1 printed `ok … flash held off`. Kit step `fw89-w2182` (the debug payload built from
main with the gate, 921600).

- **Held off:** `w2182: id 0x574b1002, flash LED held off (0x41C = 0x<lo>, 0x420 = 0x<hi>)`
  (`hal/src/dif/w2182.c:29`), `display: panel strap <abc>: …` (`platform/display/display.c:82-90`),
  `display: ssd1286 132x176` (`:121`), `fw89_main: ui 0`. The backlight comes on at level 1 and
  the flash LED stays dark. The screen most likely stays white or shows garbage: the chip's own
  display set-up isn't reproduced yet. Report what the screen shows and the strap value.
- **Not held off:** `w2182: flash LED not held off (…): powered down, no backlight`
  (`w2182.c:34`), `dif: no display without the W2182` (`:38`), `fw89_main: ui -19`; screen and
  backlight stay off, the console works.
- `light: boost refused: the W2182 doesn't hold the flash LED off` (`hal/src/light/light.c:87`)
  or `pmic: refused 0x14 = 0x3e`: the gate stopped a boost. Report it.
- `display: panel strap <abc>: lr38826a` or `pcf8882 …, which FW89 has no driver for`
  (`display.c:90`): the display stays off, the rest runs.
- End with `fw89 poweroff` ([D9](#d9-switch-off)) or the battery.

Then D2 (kit step `fw89`, the clock fix, the W2182 unpowered: `ui -19` is expected there) and the
rest of D on the S75.

## Ending a session and hangs

Every payload can end without a battery pull ([ramboot.md](ramboot.md), "Ending a session"). The
PMIC's window watchdog switches the phone **off**, not restarts it: with no charger it stays off
until the red key is pressed ([hw/watchdog.md](hw/watchdog.md), "FW89's policy"; the maximum
window is probably 3 s, at least 2.2 s, facts 21–22).

| Situation | What happens | What to do |
|---|---|---|
| Before the payload runs (boot ROM, preloader) | after a lost request the preloader stops serving PM_WADOG; the PMIC switches off within seconds ([uart-boot.md](hw/uart-boot.md) fact 17) | wait, then retry |
| chip_id | serves the watchdog for ever | battery out |
| Bare payload | switches itself off after `HB 20`; a CPU hang stops the toggles, so the PMIC switches off within about 3 s | wait; after `SDRAM FAIL`: battery out ([C](#c-fw89-bare-metal)) |
| W2182 probe | switches itself off about 10 s after `# result` | wait |
| Full FW89, normal | `fw89 poweroff`, or hold the red key in the UI | [D9](#d9-switch-off) |
| Full FW89, UI hung | the UI is a watchdog client (20 s): `wdt: ui missed its heartbeat …`, the PMIC switches off; worst case about 27 s | wait up to a minute |
| Full FW89, kernel or watchdog thread stuck | the 2 s lease runs out (`wdt: lease ran out, switching off`, `watchdog.c:73`, if it can still print); the PMIC switches off | wait up to a minute |
| Full FW89, another thread hung, UI fine | the phone stays on (only registered clients count) | `fw89 poweroff` or the red key held in the UI |
| Full FW89, `ui -19` or another UI failure | no client registered: FW89 keeps the phone on (S75 run 5) | `fw89 poweroff` |
| Nothing above works | – | battery out |

**EL71:** prefer steps whose ending has been seen to work on the EL71: `fw89 poweroff` (run 3).
The bare payload's self-ending is new (D47); see it once on the EL71 before relying on it, and
note that `SDRAM FAIL` and chip_id need the battery out.

## PMIC writes per stage

RAM-boot images check every PMIC write against the audited list in [ramboot.md](ramboot.md), "PMIC
allow-list" (traced stock values, [hw/pmic-stock-writes.md](hw/pmic-stock-writes.md)), and refuse
anything else with `pmic: refused 0x<reg> = 0x<value> (not a stock write)`
(`hal/src/i2c/i2c.c:187`). On a PMIC whose id isn't 0x85 or 0x05 every write is refused
(`i2c.c:179`).

| Stage | PMIC writes | Expected refusals |
|---|---|---|
| B. chip_id, C. bare, W1. probe | none (only the PM_WADOG pin) | – |
| D1 start | IRQ_MASK_1 0x0A, IRQ_MASK_2 0x40; never CHARGE_CONTROL | none |
| D3 backlight | LIGHT_ENABLE, LIGHT_PWM1 0x08 up to 0x40, LIGHT_CONTROL 0x3E on, 0x3A off (S75: the boost values only while the W2182 holds the flash LED off) | none |
| D7, D8 sound | SUPPLY_MODE 0x06, SUPPLY_ENABLE_1 0x1D, the audio gains and switches at the stock's values, GAIN_4_5 between step 2 and the stock's maximum | none (S75 headset: not allowed, never traced) |
| D9 switch-off | SUPPLY_ENABLE_1 0x0D, LIGHT_CONTROL 0x3A; EL71 POWER 0x14 | S75: `pmic: refused 0x0e = 0x14` |
| Every full FW89 start, and `fw89 radio on` (D13) | RF_VOLTAGE 0x12, RF_ENABLE 0x01, RF_VOLTAGE 0x1A, RF_ENABLE 0x03 | none |

Any other `pmic: refused` line: note it, stop that feature (the write didn't happen) and report it.

## Optional steps (risk class *some*)

Not planned. Each happens only if the owner asks for it after reading it.

### O1. Charging

**Risk:** charging current and its limits are the PMIC's own and undocumented
([hw/charging.md](hw/charging.md) facts 20–22); FW89 v1 only reads the charger state and never
programs a current or sets CHARGE_CONTROL bit 3 (D34). In RAM boot even the stock's start-up
bit-3 clear is skipped ([ramboot.md](ramboot.md)). What the PMIC does on its own with a charger
in: it charges, supervises the battery (overvoltage, unexpected charging) and records the turn-off
reason. **What could go wrong:** a PMIC that charges differently with FW89's register state than
with the stock's; unlikely, since FW89 leaves the charger registers at their reset values as the
stock does without USB. **Recovery:** unplug the charger. With the owner present throughout, the
stock first as the reference (T7.4 brief, "From T3.5b"):

1. Stock: charger in with the phone on and off; note the charging indication, the battery voltage
   after 10 and 30 minutes against a multimeter, the battery's temperature by hand, and that the
   stock ends with "full".
2. FW89 (debug RAM boot): `power-info: charger=absent state=none` before; after plugging in
   `charger: charger, events 0x02 (status …)` (`platform/power/charger.c:52`) and
   `charger=present state=charger`; unplugging gives `events 0x01`; a USB host `state=usb`. No line
   at all: the PMIC interrupt or the status bits are wrong: stop.
3. FW89 charging: voltage every 10 minutes for an hour against the multimeter, temperature by hand.
   It must rise like the stock's and stop rising when full. **Stop** at a warm battery, above
   4.25 V on the multimeter, or a `charger:` line with events 0x10 (supply short), 0x20
   (unexpected charging), 0x40 (battery overvoltage) or 0x80 (PMIC overtemperature, which
   switches FW89 off).
4. Start reason: phone off, charger in: the stock starts in its charge-only mode; FW89 starts
   powerd's charge mode (`fw89_main: powerd 1`, `fw89_main.c:175`) and `power-info` shows
   `start=charger`; with END held `start=key`.
5. Open questions to answer on the way: CHARGE_CONTROL's value at start, and whether IRQ_STATUS
   bits stay set while the charger is in.

### O2. Card writes

No longer optional: every RAM-boot image writes the card as a flash image does (owner, D38
amended 2026-12-10: "card was read-only, that was not intended"; the `--card-write` build is
gone). **Risk:** a FAT bug could damage the card's file system.
**Recovery:** back the card up on the PC first and restore it from there. Watch:
`platform/sd`'s busy polling on a real card (the emulator programs instantly,
[emu-gaps/2026-12-06-sd-card-programs-instantly.md](emu-gaps/2026-12-06-sd-card-programs-instantly.md)).

### O3. Levels above the stock's

None exist: the allow-list stops at the stock's maxima. Not offered.

### O4. Flash stage (plan)

Writing FW89 into the firmware slot. **Not planned and not recommended now:** FW89 runs in full
from RAM boot (D38), and the owner wants no flash write unless needed. It is written down so that
the owner can judge it if it ever is.

**Why it is class *some*.** Beyond the write itself, a flash build does things RAM boot never does
([ramboot.md](ramboot.md), "What is different from a flash image"): it sends flash commands
(burst mode and the read configuration, then sieffs writes to `/data` and the crash log), sets
up SDRAM itself, writes the PMIC without the allow-list (the start-up CHARGE_CONTROL bit-3 clear;
SUPPLY_ENABLE_1 by read-modify-write; POWER on the S75), and starts at backlight level 5 and
volume step 10/12. And until it is restored, the phone has no stock firmware (D3: no dual boot).

**Prerequisites,** all of them:

1. The owner's explicit go, for one phone.
2. Every RAM-boot stage above passed on that phone.
3. Backups as in [A](#a-backups): two identical reads, compared with the older dumps, kept regions
   cut out, two copies.
4. D42's change: flash builds write SUPPLY_ENABLE_1 as the stock's whole value 0x1D (done
   2026-12-14, `hal/src/pmic/pmic_audio.c`).
5. The [region-file command](#region-files-for-the-flasher) in fw89img.
6. A web-tools driver for the phone that marks BCORE as `bootcore` and EELITE and EEFULL as
   `nowrite` (`MCUMemAreaNN = name, address, size, bootcore|nowrite`): the flasher then skips any
   block in them on a write ("Skip bootcore" ticked, the default; no-write areas are always skipped
   by default). sieflasher's `emulator.vkd` marks none, so it doesn't qualify as it is.
7. A rehearsal of steps 1–5 below against the emulator (sieflasher's e2e set-up drives the web
   tools' flasher library against pmb887x-emu), on a copy of the backup.

**Recovery path.** The boot ROM's UART load runs before anything in the flash is used, but on the
EL71 the bootcore decides whether the uploaded loader runs ([hw/uart-boot.md](hw/uart-boot.md)
facts 20-27): a keyless loader runs only if the firmware slot's hook at 0xA008FE00 supplies the
phone's boot key. The stock firmware's does, and FW89 images carry one since 2026-12-14 (D95). A
half-written slot without FW89's startup block, or an FW89 image from before that, has none (the
kits write the startup block first for this reason): then only a loader with the phone's own key
(EEPROM block 52 at offset 0x40 of the loader) connects. Prepare such a private driver from the
backup before the first write. The bootcore is never written (D3).

**Steps:**

1. **Kept regions first:** connect; read BCORE, EELITE and EEFULL ("From Address", "Size" from
   the table in [A](#a-backups), **Read Memory**), and **Compare with file ...** against the cut
   kept files. Identical, or stop.
2. **Prove the recovery on one block** (D38): read one 256 KiB (EL71) or 128 KiB (S75) block of
   the stock firmware region, for example at offset 0x100000; open the same block cut from the
   backup (**Open File ...**, name ending in `_From_0010`), **Write Memory**, check the
   confirmation's address, then read the block back and compare. Switch the phone on: the stock
   firmware must start. The web-tools flasher erases and programs every block that the file
   covers whole, without comparing first (only partly covered blocks are compared: `@sie-js/flasher`
   `PhoneDevice.writeAtAddress()`), so this is a real write even with equal data. A cable fault
   during it can leave the block half-written: the stock then may not start, and the same write
   repeated repairs it.
3. **Write the region files** one at a time (**Open File ...** sets From Address and Size from the
   name and length; check them against the manifest; **Write Memory**; confirm). After each,
   **Read Memory** over the same range and **Compare with file ...**: identical.
4. **Kept regions again** as in step 1.
5. **First flash start:** switch on with the cable in and a terminal at 115200 (flash builds'
   console rate). Expected the flash banner without "ram-boot": `FW89 <id> board=<b> hwid=<n>
   cpu=104 os=nuttx` (`pmb887x_start.c:64-76`), then the D1 lines with `data: /data sieffs,
   <n> blocks of <k> KiB at 0x<addr>` (`fw89_data.c:391`).
   - Nothing at all, or the phone switches off after a few seconds: FW89 didn't take the PMIC
     watchdog in time. End: it is off; recover with step 6.
   - The phone restarts every few seconds: the SCU watchdog (3 s after reset, disabled by FW89's
     first instructions, [hw/watchdog.md](hw/watchdog.md) "How long FW89 has") wasn't stopped. The
     boot ROM runs at every restart, so the flasher can still connect: recover with step 6. A
     restart loop the flasher can't interrupt is a stop condition.
6. **Back to stock:** write the backup's bytes back over exactly the ranges the manifest says were
   written (fw, stock, crashlog, data; the apps region too if it was erased), read back and
   compare, then the kept regions as in step 1. The stock firmware starts as before, with its
   old file system and settings. A whole-region restore is long: the e2e tests' whole-fullflash
   write takes about an hour in the emulator.

**What could go wrong, and how likely:**

| What | Likelihood | Effect | Recovery |
|---|---|---|---|
| Cable fault or interruption during a write | possible (the cable failures of D42 were in speed switching; reads at the chosen rate show its reliability) | a half-written block | rewrite the same file; the boot ROM path still works |
| Flasher driver or loader bug writes outside the file's range | unlikely; untested on these phones | kept regions damaged; the EEPROM data can't be recreated without the backup | the driver's `bootcore`/`nowrite` areas stop it; the kept-region comparison of step 4 shows it; restore that region from the backup only after checking it's this phone's |
| FW89 flash build doesn't start | likely the first time | the phone is off or restarting | step 6 |
| FW89 writes the flash wrongly (sieffs, crash log) | possible | `/data` lost | FW89's own data only; the stock is restored from the backup |
| The bootcore or EEPROM is written | prevented three times (fw89img's refusal, the driver's areas, never writing a kept file) | – | – |

## Region files for the flasher

**Specification for a later task** (not implemented yet; the brief asked for it here, this
task was limited to documents). A new fw89img command:

```sh
tools/fw89img/fw89img regions --board el71|s75 --image build/<board>/fw89-<board>.img \
  --base <the phone's backup> [--data-image FILE] --out DIR
```

1. Loads the board file and checks the base and the image exactly as `build-flash` does (steps
   1–3 of [../tools/fw89img/README.md](../tools/fw89img/README.md)), so the base must be the
   phone's own backup.
2. Writes one raw file per region to write, named `<board>-<region>_From_<HHHH>.bin`, where
   `HHHH` is the flash offset in 64 KiB units in **exactly four** hex digits. The web-tools flasher
   reads the start address from that suffix and accepts only two or four digits
   (`@sie-js/flasher` `getAddrFromFileName()`):

   | Region | File | Contents |
   |---|---|---|
   | fw | `_From_0008` | the image, padded with 0xFF to a whole block |
   | stock | `_From_00F8` | the stock region as `build-flash` builds it (index and blobs from the base), padded to a block |
   | crashlog | `_From_00FC` | all 0xFF (the region holds stock code after a stock phone) |
   | data | `_From_0180` | the sieffs image (`--data-image`, as `tools/fw89.py flash` stages it, D68); whether a shorter file is enough because sieffs formats an empty region at mount is for that task to confirm in the emulator |
   | apps | no file | "leave": nothing in v1 reads or writes it (D43); an all-0xFF file is an optional extra |
   | spare, spare_lo | no file | not used by v1 |
   | BCORE, EELITE, EEFULL | `kept/<name>_From_<HHHH>.bin` | cut from the base, **for comparing only**; the manifest marks them "never write" |

3. Writes `manifest.json`: board, base SHA-256, image SHA-256, and per region its name, kind,
   flash offset, size, file, SHA-256 and action (`write`, `leave`, `compare`).
4. Refuses (and writes nothing) if any `write` range overlaps a kept region, isn't block-aligned,
   or extends past its region.
5. Doesn't touch the base and never writes files into the repository (output under `build/`):
   the files hold the phone's own data.

The ranges of the manifest are also the ranges [step 6](#o4-flash-stage-plan) restores from the
backup.

## Emulator gaps: what to watch on the phone

Every entry in [emu-gaps/](emu-gaps/) is a place where the phone may behave differently from the
emulator.

| Gap | Phones | What to watch on the phone | Step |
|---|---|---|---|
| [AC_TX reads low under the USART, fixed upstream](emu-gaps/README.md#fixed-upstream) | el71, s75 | `fw89 audio lines` with the cable, the headset and the charger: which accessory codes the real lines give | D12, O1 |
| [AFC has no effect](emu-gaps/2026-12-06-afc-no-effect.md) | el71, s75 | telephony only (after v1) | – |
| [AMR calls drop](emu-gaps/2026-12-06-amr-call-radio-link-timeout.md) | el71, s75 | telephony only | – |
| [Battery ADC fixed, fixed upstream](emu-gaps/README.md#fixed-upstream) | el71, s75 | `power-info` mV against a multimeter, falling with use; low alerts on a long discharge | D5 |
| [bsp default 1,625,000 baud on an FT232R](emu-gaps/2026-12-06-bsp-default-speed-ft232r.md) | any | always pass `--speed` with an FT232R | kit |
| [Lost SET_SPEED not recovered](emu-gaps/2026-12-06-bsp-set-speed-unrecoverable.md) | any | `Timeout, preloader is not responding.` after `CPU detected`: the phone switches itself off; the host pause or 115200 | all loads |
| [Built-in cell: large LLC frames, fixed upstream](emu-gaps/README.md#fixed-upstream) | el71 | telephony only | – |
| [NOR operations instant, fixed upstream](emu-gaps/README.md#fixed-upstream) | el71, s75 | flash builds only: real program and erase times, `/data` latency, `fw89 rww` | O4 |
| [EBU write protect ignored, fixed upstream](emu-gaps/README.md#fixed-upstream) | el71, s75 | RAM boot: nothing to see (one of four layers); flash builds: a missing `wp_off` shows as failing `/data` writes | O4 |
| [SDRAM timing not modelled](emu-gaps/2026-12-06-ebu-sdram-timing-not-modelled.md) | el71, s75 | RAM boot uses the preloader's SDRAM settings (`SDRAM OK` on both phones); FW89's own SDRAM set-up runs first in a flash build | C, O4 |
| [EGPRS uplink silent](emu-gaps/2026-12-06-egprs-uplink-tbf-silent.md) | el71 | telephony only | – |
| [EL71 board names, fixed upstream](emu-gaps/README.md#fixed-upstream) | el71 | key-log prints `MUSIC` for DIRECT LINE and `PTT` for play/pause; the slider pins' names are swapped | D4 |
| [EL71 card detect polarity, fixed upstream](emu-gaps/README.md#fixed-upstream) | el71 | `(cd high)` with a card in, `(cd low)` without | D6 |
| [EL71 slider fixed, fixed upstream](emu-gaps/README.md#fixed-upstream) | el71 | `key-log: … slider <xx>` on open and close; which value is open | D4 |
| [GPTU tick rate](emu-gaps/2026-12-06-gptu-tick-rate.md) | el71, s75 | the two `tick:` lines; `now` and `rtc` advancing equally | D2 |
| [Uncached code fetch](emu-gaps/2026-12-06-memory-timing-uncached-code-fetch.md) | el71, s75 | flash builds: UI and decoding speed against RAM boot | O4 |
| [Uncached NOR copies](emu-gaps/2026-12-06-memory-timing-uncached-nor-copies.md) | el71, s75 | flash builds: `/data` read speed (RAM boot keeps `/data` in RAM) | O4 |
| [Microphone silent](emu-gaps/2026-12-06-microphone-input-silent.md) | el71, s75 | not used in v1 | – |
| [No MMC card](emu-gaps/2026-12-06-no-mmc-card.md) | el71, s75 | S75's RS-MMC: read done; an MMC 3.x card without EXT_CSD, card busy time in CMD1, hot plug | D6 |
| [PMIC model incomplete](emu-gaps/2026-12-06-pmic-d1094xx.md) | el71, s75 | switch-off and its turn-off reason, the watchdog switch-off, backlight levels, charger events, start by charger | D3, D9, D10, O1 |
| [RTC reseeded at reset, fixed upstream](emu-gaps/README.md#fixed-upstream) | el71, s75 | the RTC keeps counting across sessions with the battery in | D11 |
| [S68 card slot, fixed upstream](emu-gaps/README.md#fixed-upstream) | s68 | later target | – |
| [S75 stock MP3 halts](emu-gaps/2026-12-06-s75-mp3-playback-halts.md) | s75 | stock comparison only: the stock S75 plays MP3 on the phone; a listening reference once FW89's S75 sound works | D8 |
| [S75 panel strap](emu-gaps/2026-12-06-s75-panel-strap.md) | s75 | the `display: panel strap <abc>` value with the W2182 powered | W2 |
| [S75 TCH measurements](emu-gaps/2026-12-06-s75-tch-measurements-invalid.md) | s75 | telephony only | – |
| [S75 W2182 missing](emu-gaps/2026-12-06-s75-w2182-missing.md) | s75 | the W2182 steps; the flash LED stays dark | W1, W2 |
| [SD reads without access time](emu-gaps/2026-12-06-sd-card-no-read-access-time.md) | el71, s75 | `fw89 card raw` and `card sum` KiB/s on the real card; the time mediad takes to index it | D6 |
| [SD programs instantly](emu-gaps/2026-12-06-sd-card-programs-instantly.md) | el71, s75 | card writes only | O2 |
| [Sleep stall without the data cable, fixed upstream](emu-gaps/README.md#fixed-upstream) | el71, s75 | FW89's idle is WFI only (`os/nuttx/arch/pmb887x/pmb887x_idle.c:7-8`), no SCCU sleep; check that FW89 keeps running with the cable unplugged (the clock advances in the UI) | D12 |
| [SSD1286 id not readable](emu-gaps/2026-12-06-ssd1286-no-id-read.md) | s75 | nothing in v1 (FW89 uses the strap, as the stock) | W2 |
| [TPU TX decoders](emu-gaps/2026-12-06-tpu-tx-decoders.md) | el71, s75 | telephony only | – |
| [USART rate not enforced](emu-gaps/2026-12-06-usart-rate-not-enforced.md) | el71, s75 | a garbled console means a rate mismatch; the rates per cable under [The kit](#the-kit) | all loads |
| [No write-protected card](emu-gaps/2026-12-07-no-write-protected-card.md) | el71, s75 | flash builds: a card whose CSD is write-protected mounts read-only | O4 |
| [S75 loudspeaker gain not captured](emu-gaps/2026-12-07-s75-loudspeaker-gain-not-captured.md) | s75 | once S75 sound works: each volume step louder, the top step as loud as the stock's top step | D7 |
| [S75 W2182 host bus](emu-gaps/2026-12-07-s75-w2182-host-bus.md) | s75 | the probe's id, GPIO read-back and the 38 register values | W1 |

## Sources

- [decisions.md](decisions.md): D3, D8, D25, D27, D29, D34, D38, D42–D47.
- [ramboot.md](ramboot.md): builds, guarantees, allow-list, load times, ending a session.
- [hw/uart-boot.md](hw/uart-boot.md), [hw/watchdog.md](hw/watchdog.md), [hw/pmic.md](hw/pmic.md),
  [hw/charging.md](hw/charging.md), [hw/w2182.md](hw/w2182.md), [hw/timers.md](hw/timers.md),
  [hw/s75-hardware-run-1.md](hw/s75-hardware-run-1.md),
  [hw/el71-hardware-run-1.md](hw/el71-hardware-run-1.md).
- The owner's kit and its per-phone notes (outside git).
- web-tools (`/workspace/web-tools`, d7d645e): `src/pages/Flasher/FlasherPage.tsx` and
  `@sie-js/flasher` (`PhoneDevice.writeAtAddress()`, `isSkipWritingInBlock()`,
  `getAddrFromFileName()`); sieflasher `tests/loaders/emulator.vkd` and `tests/README.md`.
