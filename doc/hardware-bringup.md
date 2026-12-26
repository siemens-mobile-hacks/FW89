# Hardware test checklist

What to do, watch and record when FW89 runs on a real phone: the first run on a phone or model, the
check of each feature, and the tests after an installation. Loading and what a RAM boot may write
are in [ramboot.md](ramboot.md); backups, installing and going back are in [install.md](install.md).
GSM tests on a network are in [gsm.md](gsm.md).

**The order is fixed:** emulator first; then backups; then RAM boot, feature by feature; only then
an installation, charging last. Only the owner of a phone touches it ([../AGENTS.md](../AGENTS.md),
"Flash safety"). Serial lines quoted here show `<…>` where the value varies.

## Risk classes

- ***none***: take the battery out, or let the phone switch itself off, and it is as before, apart
  from files FW89 wrote and the AFC calibration it saves in EEFULL as the stock does
  ([ramboot.md](ramboot.md#what-may-be-written)). Reads, UART boot, and a RAM boot doing what the
  stock does.
- ***some***: any other flash write outside the FFS, charging, or a PMIC value the stock doesn't
  use. Only with the owner's agreement for that step, after reading its risk.

What can still go wrong in a *none* step:

| What | How it shows | What to do |
|---|---|---|
| Cable, adapter or plug | `boot.sh` stops with a timeout; garbled console | battery out or wait for the switch-off; reseat; 115200 |
| Lost speed switch | `Timeout, preloader is not responding.` after `CPU detected` | nothing ran, the phone switches itself off; use 115200 |
| Battery moved in its contacts | the phone dies; the next start shows an undervoltage bit in `last turn-off` | re-seat, note it |
| **A light on the back** (the S75's camera flash LED) | – | **battery out at once**: a flash LED left on heats up. Report it |
| Loud sound | – | start at a low volume, never with the phone at the ear |

## Every session

1. Charger unplugged. One phone on the cable; keep another on the stock firmware for comparison.
2. Battery charged, and [a verified backup](install.md#1-back-up) of this phone. Back the card up
   too if its files matter: FW89 writes it.
3. Never: flasher89, a full fullflash write, another phone's files, or `fw89 time set` and clock
   changes on a phone whose stock clock matters.
4. Keep the whole console log. Note the `last turn-off` value of every start: it tells how the
   session before ended.
5. End without pulling the battery where possible ([below](#ending-a-session-and-hangs)).

## Stop conditions

End the session (battery out if needed) and report, for any of:

- any light from a camera flash LED or the EL71's slider LED;
- heat at the battery or the back, or a smell;
- a battery reading more than about 100 mV away from a multimeter at the battery's contacts;
- an unexpected `pmic: refused …` line ([PMIC writes](#pmic-writes-per-stage));
- a reset loop. A RAM boot can't make one: the PMIC watchdog switches off rather than resets, and
  the preloader disables the SCU watchdog. On an installed phone one that the flasher can't
  interrupt is a stop condition;
- `EBL code is denied by bootloader.`: a secure chip; nothing ran;
- a storage recovery prompt you didn't expect: choose Off.

A white, black or garbled screen, a silent speaker or a failed feature isn't a stop condition: note
it and go on, or end the session.

## A. Backup

As in [install.md](install.md#1-back-up): two identical reads, compared with older dumps. Risk
*none*, reads only.

## B. The bsp's chip_id

Risk *none*. Proves the cable and the boot ROM path with no FW89 code.

```sh
git -C third_party/bsp submodule update --init third_party/printf   # once
cmake -S third_party/bsp/examples/chip_id -B tmp/chip_id -DBOARD=siemens-s75 && cmake --build tmp/chip_id
third_party/bsp/boot.sh -d /dev/ttyUSB0 --speed 115200 tmp/chip_id/app.bin
```

Expected: `SCU_MANID=1823` and `SCU_CHIPID=1B1x`, the low byte being the chip's revision. It serves
the watchdog for ever: end it with the battery.

## C. Bare metal

Risk *none*. FW89's boot code, clock switch and an SDRAM test; no PMIC register write.

```
FW89 <git id> board=<b> hwid=<n> cpu=208 sdram=16 ram-boot (flash read-only)
SDRAM OK 15
HB 1
…
HB 20
PM_WADOG: no longer served, the PMIC switches the phone off within about 3 s
```

Then load full FW89 before the stock runs: `last turn-off 0x02 watchdog-max` confirms the
self-ending. After `SDRAM FAIL addr=…` the payload serves the watchdog for ever: battery out.
Nothing after `cut here` means it didn't start, and the phone goes off within seconds.

## D. Full FW89, feature by feature

Risk *none*: a RAM-boot debug build, stock PMIC values only, low backlight and volume. One feature
per session where possible.

### D1. Start

| Line, in about this order | |
|---|---|
| `FW89 <git id> … os=nuttx ram-boot (FFS read-write)` | |
| `flash: …`, `flash id: …`, `imei: …` | note the flash IDs |
| `tick: GPTU0 <hz> Hz against the STM`, 1 s later `tick: 100 ticks in <n> GPTU0 interrupts` | [hw/timers.md](hw/timers.md) facts 9, 11 |
| `pmic: id 0x<id> (<Dialog\|ST> …), last turn-off 0x<bits> <reason>` | `type 15 unknown, as the stock` is a part the stock doesn't know either: note it |
| `power: battery calibration v1 gain <g> offset <o>` | |
| `data: /data /cache /config the phone's FFS, READ-WRITE: …` | |
| `storaged: …` | D6 |
| S75: `w2182: id 0x574b1002, flash LED held off (…)` | else no display and no backlight |
| `display: …` | |
| `dsp: booted mask 0x0801 stream 14752 bytes …` | |
| `fw89_main: ui 0` | `ui -19` on an S75 whose W2182 didn't answer |

Values seen on the owner's phones:

| | S75 (SW v47) | EL71 (SW v45) | S66 |
|---|---|---|---|
| SCU_CHIPID | 1B10 | 1B11 (r17, not secure) | 1A05 |
| Hardware ID | 400 | 408 | 333 |
| PMIC | 0x25, ST model 5 revision 4 | 0x85, Dialog model 5 revision 0 | |
| Battery calibration | gain 2987, offset 6419 | gain 2904, offset 6218 | |
| Flash | two dies 0001:227E:2230 | 0020:8819 | |

Harmless: the EL71's `display: jbt6k71 id 0x0000, expected 0x7114` (the picture works; why the read
fails on hardware is unknown) and `sim: no ATR` without a SIM. End the session on `dsp: refused`,
`fw89_main: bus FAIL`, `dif: DMA timeout` or
`pmic: refused 0x<reg> (the PMIC's identification wasn't read)`.
`display: panel strap <abc>: … no driver` leaves the display off; the rest runs.

### D2. Time

`fw89 time`, wait a minute by a watch, `fw89 time` again: `now` and `rtc` must both advance by about 60.
Across a switch-off and a stock session the RTC must keep counting. After a battery pull it loses the time.

### D3. Display and backlight

`fw89 display-test`: the patterns look right, the screen goes dark at `backlight off` and comes back
after `sleep out`. On the EL71 and E71 the panel's sequences are the stock's
([hw/display.md](hw/display.md)); on the S75 and S68 they aren't, so a panel that stays blank there
is the likely kind of failure. Brightness 1 to 5 in Settings:
every camera and slider LED stays dark at every level.

### D4. Keys

`fw89 key-log`, then every key once, END for 1.5 s, one key held for a second. Compare each role
with the key's label ([hw/keypad.md](hw/keypad.md)). On the EL71 open and close the slider: each
move prints `slider <xx>`. `fw89 key-log` again switches it off.

### D5. Battery

`fw89 power-info` against a multimeter on the battery's contacts, again after 10 and 30 minutes.
Within about 30 mV is good; more than 100 mV off is a stop condition.

### D6. Memory card

`storaged: card <blocks> blocks <n> MiB <sd|sdhc|mmc|mmchc> clock <hz> … (cd <high|low>)`, then
`storaged: mounted /card`. The card-detect level with a card in is high on the EL71, low on the S75.
Then `fw89 fs ls /card`, `fw89 card sum /card/<file>` (the CRC-32 must equal the PC's) and
`fw89 card raw 2048`.

| Failure | Meaning |
|---|---|
| `card unusable -110` | the card stayed busy in CMD1 for 1 s |
| `-124` | no 2.8–3.0 V bit, or a sector-mode card without EXT_CSD |
| `-5` | an error bit in a response |
| `mount failed` | not FAT |
| `read … failed (-84), retrying, status=N left=N` | CRC errors on the bus ([hw/mmci.md](hw/mmci.md) fact 12). `status` is MCI_STATUS (hex) and `left` MCI_DATACNT of the last data error; with -5, status bit 5 is a receive overrun |

### D7. Sound and music

`fw89 tone 1000 2` with the phone on the table: the tone is heard and `tone: done … underruns=0`.
Raise the volume a step at a time while music plays; the top step is the stock's maximum. Play WAV,
MP3 and AAC: start, seek, pause, next, background play, sleep. `fw89 audio stats` shows underruns.
Then a headset (EL71): the cable and the headset share the connector, so without a console;
unplugging it pauses playback. Pause before plugging, and listen for pops and hiss.

### D8. Switch-off

`fw89 poweroff`, then Switch off in the menu. The phone must be off within 5 s. On the S75
`pmic: refused 0x0e = 0x14 (not a stock write)` is expected. The next start's `last turn-off` tells
what acted: bit 3 (0x08, by-register) the POWEROFF request, bit 2 (0x04, watchdog-min) the watchdog
toggles. `dsp: PW_DOWN refused … clock gated instead` is expected.

### D9. Watchdog

`fw89 wdt-hang 1000`: `wdt: wdt-hang missed its heartbeat …, switching off` after a second, and the
phone is off within about 3 s. The next start shows `last turn-off 0x02 watchdog-max`.

### D10. GSM

A RAM boot registers on the network with the SIM in it, like the stock. For a receive-only first
look, type `fw89 radio tx off`, then `fw89 restart` and load again (`telephony: transmit off` at the
start).

| Line | Meaning |
|---|---|
| `telephony: l1 start 0`, `telephony: start both 0` | layer 1 and the stack are up |
| `sim: up, ATR …` | the card answered ([hw/sim.md](hw/sim.md)) |
| `telephony: pin required` | type it as on the stock; stop after one wrong try, it counts there too |
| `telephony: pm scan … top <arfcn>/<rxlev>` | all channels at the minimum means nothing reaches the receiver |
| `telephony: fbsb <arfcn> … outcome=0` | a cell found |
| `telephony: registered <network> signal <1-4>` | on the network; `unregistered` while receive only |

`fw89 radio off` stops the radio at once. Do that first if anything looks wrong around these lines.
To report a failure, send the whole log, which network and how many bars the stock shows in the same
spot, and the output of `fw89 radio`. With no cell after 2 minutes, the last `fbsb`, `fbsb sweep`
and `pm scan` lines matter most. The log holds the IMSI: remove it before sharing.

## E. Charging

Risk *some*: on some phones FW89 doesn't charge the way the stock does yet. **Skip it on a phone
whose charging is under investigation** ([hw/charging-overvoltage.md](hw/charging-overvoltage.md)).
Installed images only; a RAM boot never touches charging. Stay with the phone, with a healthy
battery and a known good charger.

1. **The stock first**, as the reference: battery voltage on a multimeter after 10 and 30 minutes,
   the battery's temperature by hand, and that it ends with "full".
2. **FW89:** `fw89 power-info` before plugging in; afterwards a `charger: …` line and
   `state=charger` (`state=usb` on a PC). No line at all: the PMIC's interrupt or status bits are
   wrong, stop.
3. The voltage every 10 minutes for an hour. It must rise as the stock's did and stop rising when
   full. **Stop at a warm battery, above 4.25 V on the multimeter, or a `charger:` line with events
   0x10 (supply short), 0x20 (unexpected charging), 0x40 (battery overvoltage) or 0x80 (PMIC
   overtemperature).**
4. Switch off with the charger in: the charging screen comes up. Unplug, and start normally. Plug
   the charger into a phone that is off.

Never force a threshold or leave charging unattended.

## F. After an installation

Prerequisites: every step above passed on that phone, and the backup is verified. Before the first
install, make a loader with the phone's own key from the backup and keep it private: it is the way
back if a write stops halfway ([install.md](install.md#5-when-fw89-doesnt-start)). On a model nobody
has flashed yet, first prove the way back: write one block of the stock's firmware region from the
backup, read it back, and start the stock. The flasher erases and programs every block a file
covers, even with equal data.

An installed image does what a RAM boot never does: it sets up SDRAM and the flash's burst mode
itself, writes the PMIC without the allow-list, charges, and writes the apps area and the crash log.
So watch the first start with the console on (115200), then repeat D1–D9.

First ten minutes, unplugged:

- [ ] Version, detected model, orientation, colours, screen edges, keypad light. No stray LED.
  Seconds to Home. A second cold start without the card.
- [ ] Short, held and released keys, soft keys, Back, End, repeat, dim, sleep, wake, lock.
- [ ] The menu by arrows and by digits; Russian text; status bar.
- [ ] Files: scroll fast through a large folder, open and return. A photo, fullscreen with `#`.
- [ ] Music and a video, at low volume.
- [ ] Storage: no read-only, missing or damaged volume. Create, rename and read back a test file,
  restart, read it again, delete it.

Then, one at a time:

| Area | What to do | Details |
|---|---|---|
| Video and DSP load | `fw89 dsp-bench quick`, the comparison clips | [dsp-phone-bench.md](dsp-phone-bench.md), [hardware-profiling.md](hardware-profiling.md) |
| Java | the same MIDlet three times cold and warm: launch time, keys, sound, saving, heap before and after; then with music playing | [java-games.md](java-games.md) |
| Bluetooth | on, name, icon; pair, PAN, reconnect after off and on, explicit disconnect | [bluetooth.md](bluetooth.md), [pan-ssh.md](pan-ssh.md) |
| Cable OBEX | connect, list, pull and compare a file, disconnect; the console comes back | [obex.md](obex.md) |
| USB | plug into a PC: all disks, copy, eject, compare; serial OBEX afterwards | [usb.md](usb.md) |
| Power | `fw89 power-info`, two hours asleep, wake time, charge lost | [powerd.md](powerd.md) |
| Restart | last, once: logo, light, sound, console | [hw/watchdog.md](hw/watchdog.md#restarts-on-physical-phones): open on the EL71 |

**On the S66 and other SGOLD phones** skip video, card writing, USB and the benchmarks, and note
which gaps apply ([sgold-parity.md](sgold-parity.md)). Test the keypad before and after the first
sound: tap Center, hold Down for a second, tap Up, then sleep and wake. If keys disappear, stop.
**Never choose Erase drives in a test:** it ends the simple way back.

## Ending a session and hangs

The PMIC's watchdog switches the phone **off**; it doesn't restart it. With no charger it stays off
until the red key is pressed. Its maximum window is probably 3 s, at least 2.2 s
([hw/watchdog.md](hw/watchdog.md) facts 21–22).

| Situation | What happens | What to do |
|---|---|---|
| Before the payload runs | the preloader stops serving PM_WADOG after a lost request; off within seconds | wait, retry |
| chip_id, or bare metal after `SDRAM FAIL` | serves the watchdog for ever | battery out |
| Bare payload | switches itself off after `HB 20`; a hang ends within about 3 s | wait |
| Full FW89 | `fw89 poweroff`, or Switch off | |
| The UI hangs | `wdt: ui missed its heartbeat …`; off after about 27 s at most | wait up to a minute |
| Kernel or watchdog thread stuck | the 2 s lease runs out; off | wait up to a minute |
| Another thread hangs, UI fine | the phone stays on: only registered clients count | `fw89 poweroff` |
| `ui -19` or another UI failure | the phone stays on | `fw89 poweroff` |
| Nothing works | – | battery out |

The EL71's battery is hard to take out: use payloads whose ending has been seen to work there.

## PMIC writes per stage

In a RAM boot, any `pmic: refused` line not listed here means FW89 wanted a value the stock doesn't
write. The write didn't happen: note it, stop using that feature and report it.

| Stage | PMIC writes | Expected refusals |
|---|---|---|
| chip_id, bare | none, only the PM_WADOG pin | – |
| Start | interrupt masks, the type's start values ([hw/pmic.md](hw/pmic.md) fact 5), the RF rails (RF_VOLTAGE 0x12, 0x1A; RF_ENABLE 0x01, 0x03); never CHARGE_CONTROL | none |
| Backlight | LIGHT_ENABLE, LIGHT_PWM1 up to 0x40, LIGHT_CONTROL | none |
| SIM | SUPPLY_ENABLE_1 0x1D | none |
| Sound | SUPPLY_MODE, the audio block at the stock's values | S75 headset route: never traced |
| Switch-off | SUPPLY_ENABLE_1 0x0D, LIGHT_CONTROL off; EL71 and S68 POWER 0x14 | S75: `0x0e = 0x14` |

## What the emulator can't show

Every entry in [emu-gaps/](emu-gaps/README.md) is a place where the phone may behave differently.
Watch these on hardware: flash program and erase times and `/data` latency, SDRAM timing, memory
speed of uncached code, card busy times, card errors and hot plug, the PMIC's switch-off, charging
and its turn-off reasons, the S75's W2182 (display, sound and flash LED), microphone, real radio
levels, and USB attachment.

## What to record

Mark each step **pass, fail, blocked or skipped**, with the first action that went differently.
After a run use `fw89 logs flush` and copy `/data/fw89var/logs` before the next long test rotates
it; the log leaves out the shell's replies, so keep the console log too. Remove the IMEI, IMSI and
credentials before sharing. Fullflashes and private buffers never go into a report.

```text
Model / version / boot method / clock / battery / card
Step / file name and hash / order / output device
Expected / observed / time of the first fault / repeat count
Log and line / photo or recording / how it ended
```

## Open on hardware

- Not recorded on a phone: the bare payload's self-ending, `wdt-hang`, which path ends a switch-off,
  the RTC across sessions, the slider's levels, panel sleep on the S75 and S68, the EL71's headset, and the battery
  reading against a multimeter.
- Restart on the EL71 ([report](hw/watchdog.md#restarts-on-physical-phones)).
