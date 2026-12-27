# Vibra on EL71, S75, E71 and S66

How the stock drives the vibration motor (PMIC register `0x47`), its calibration and limits, and
what FW89's `powerd` does with them.

All four stocks drive the motor through the PASIC at I²C address `0x31`. The stock supply image is
installed at startup. A pulse consists of one drive-byte write and a later zero-byte write to
register `0x47`. Stock computes the drive byte from the requested strength, the handset's motor
calibration and the measured battery voltage. A software timer controls pulse duration.

## Hardware coverage

| Phone | Motor path | Stock startup and relevant differences |
|---|---|---|
| EL71 | PMIC VIBRA output `VDD_VIBRA` to slider connector X2201 pin 24. Diagram set p9/sheet13 and p14/sheet22. | `pasic_irq_init` seeds `07 = 09` in RAM; no startup code writes the `0x47` shadow, which stays zero. `pasic_init_registers` uses `07 = 01` for types 0 and 1. Stock wrote `07 = 09` in the boot trace with ID `85`. The board's backlight uses `14[2]` for boost. [EL71 board](board-el71.md) · [PMIC facts 24–28](pmic.md#vendor-and-turn-off-reason) |
| S75 | `VDD_VIBRA` to two-contact connector XG2100 with RB548W V2100 clamping the output. Schematic p17/sheet21. | `PASIC_InitRegisterImage` seeds `07 = 09`, `47 = 00`. Both reach the bus in the startup image with ID `85`. The same motor writer handles the hardware-observed ST ID `25`. [S75 board](board-s75.md) · [PMIC stock writes](pmic-stock-writes.md) |
| E71 | PMIC D1300 `VIBRA` to `VDD_VIBRA` on XG2100, with RB548W V2100 and EMC components. Diagram set `TD_Repair_E71 Diagram Set_R1.0.pdf`, sheets 13 and 21. | `pasic_init_registers` uses `07 = 01` for types 0 and 1. The stock boot with ID `86` writes `07 = 09`, then `0D` for display boost. `07[2]` is shared with backlight. [E71 board, facts 2 and 11–12](board-e71.md) |
| S66 | Stock uses the PASIC's motor output through its SGOLD I²C v1 transport. The S66 connector mapping is unverified. | With ID `FC`, `07 = 09` and `47 = 00` are part of the startup image. Backlight boost changes `07` to `0D`, keeping bit 0 set. [S66 I²C trace](pmic-stock-writes.md#s66-diagnostic-light-subset) |

The four `PASIC_SetVibra` routines check a resource owner and their input. The register address,
drive conversion and transfer are independent of PMIC type, revision and handset HWID. For EL71 and
E71 the stock PMIC signatures `(ID & 0x87)` are `84`, `04`, `85`, `05`, `86`, `06` (types 0–5), with
a default type `0xF`. S75 recognizes the same signatures through `86`, with `06` also taking the
default. These signatures cover Dialog Mozart and ST Twigo4, including the Dialog D1601AA (`86`) and
the ST model-5 part (`25` on the owner's S75). S66's traced `FC` is a Dialog model-4 part, revision
15. The S66 decoder maps masked `84` to its local type 0, `04` to type 1 and all other signatures to
type 2 (`pasic_i2c_completion` `A10BE218`, tag 3). Its local type 2 is the fallback and is distinct
from SGOLD2's type numbering. The runtime motor writer has the same behavior on all these branches.
Preserve stock PMIC identification and startup handling for each board. Allow the common motor path
for compatible PMICs across board revisions, including replacements with a stock-supported register
map. [PMIC identification](pmic.md#vendor-and-turn-off-reason)

The schematics and the stock's motor call sites show one motor output per handset. Each checked
stock image has a single direct vibra writer. Its only hardware operation is the PASIC write.
The software interface provides motor strength and time. The voltage corresponding to a raw code,
the motor's current draw and the physical effect of the special code `0x80` remain unmeasured.

## PASIC wire sequence

1. Use the board's normal PMIC startup. The legacy image `01` and traced values `09` and
   `0D` all set `SUPPLY_ENABLE_2` (`0x07`) bit 0. Ghidra confirms that EL71
   `PASIC_SetVoltage` (A04FB25C) cases 0x10 and 0x11 change bits 0 and 1 respectively
   in the shadow at A8D9E72F and transfer it to register 7. The selector alone does
   not establish that bit 0 enables the motor. The BSP calls it `VREGUSB_EN`, and
   neither `SetVibration` nor `PASIC_SetVibra` changes it. FW89 clears the drive, checks
   for the stock bit state and declines starts if it is absent. Vibration never changes
   register 7. The shared USB and backlight paths remain in control of their own bits.
2. Encode normal compensated level `L` in the range `0..100` as `floor(L * 84 / 100)`. Send a
   one-byte register write `START, 62, 47, code, STOP` (hex bytes, with I²C ACKs as usual).
   `62` is the write address on the wire. Pass the seven-bit address `0x31` to an API that
   shifts it. Low-level examples are `L = 0 → 00`, `20 → 10`, `50 → 2A`, `100 → 54`.
   A sufficiently low compensated level can quantize to zero. Duration and requested alert
   strength are absent from the I²C payload.
3. Stop by writing `47 = 00`. Keep `07[0]` set between pulses, during pauses and after stop.
   Stock sends zero when active and treats an already stopped motor as success. There is no
   inter-register delay or per-pulse warm-up operation in the traced control path.

`PASIC_SetVibra` accepts one other input, decimal `280` (`0x118`), and maps it to the single
byte `0x80`. Other inputs above 100 fail without a transfer. All direct calls to this writer
in the four reference builds come from `SetVibration` and supply zero or a byte from the
battery-compensation curve. Regular alerts cannot produce the `280` input. Keep `0x80` separate
from the normal level range and out of ordinary alert requests. Its electrical behavior requires
hardware evidence before use. The stock takes the input comparison as signed. FW89's interface
accepts only `0..100`.

For ordering, stock submits one transfer with completion tag `0x70`. The asynchronous completion
updates the status for the resource-4 owner. The helper can also use a direct polled write when
the bus is in polled mode. In either case, the hardware transaction is a single byte to `0x47`.
FW89 uses a synchronous, serialized PMIC write, reports a transfer error and keeps a failed
stop distinct from a confirmed stop. PASIC ownership IDs, completion tags and the status values
used by stock callers have no representation on the wire.

## Calibration and admission

### EELITE block 147 (`0x93`)

FW89 reads the handset's preserved EELITE with `platform/power/eelite.h`. The offsets below
are from the start of the fullflash. The format is the block **payload**, after removal of any
storage framing by the EELITE reader. The sample blocks in all four phones are outer version 0,
150 bytes. The stock parser tests the payload fields below. The outer version and size are sample
observations, so they do not by themselves determine whether the payload is usable.

| Phones | EELITE flash offset / size |
|---|---|
| EL71, E71, S68 | `0x00040000 / 0x40000` |
| S75 | `0x00040000 / 0x20000` |
| S66, S65, SP65, CX65, CX70, M65, C65, C6V, C72, SL65 | `0x00FE0000 / 0x20000` |
| C75, ME75, CF75, CX75, M75, SK65 | `0x00020000 / 0x20000` |

| Payload offset | Meaning |
|---|---|
| `0` | Format byte. Stock accepts 0 or 1. This byte is stored and is not used to select a different drive path in EL71. |
| `1` | Number of strength curves `N`, accepted range 1–10. |
| `2..9` | Skipped. |
| `10` onward | `N` consecutive variable-length curves, starting with the lowest usable strength. |

Each curve is a byte count `M`, an unsigned **big-endian** 16-bit minimum voltage `V0` in mV, an
unsigned **big-endian** 16-bit voltage step `dV` in mV, then `M` one-byte compensated levels. The
next curve begins `5 + M` bytes after this one. Only the declared `N` curves are consumed. Stock
checks `M ≤ 5` at parse time, and its parser offset is byte-sized. When interpolating it tests that
the selected adjacent levels are non-increasing and their voltage interval is positive, but this
test only raises a pickoff: if the error is allowed to return, the formula runs anyway. FW89
(`platform/power/vibra_curve.c`) checks bounds before reading, and requires 2–5 samples per curve, a
positive `dV`, an in-range last knot and non-increasing levels in `0..100`. One unusable curve
rejects the whole set. The observed calibrated curves use 2 or 4 samples. All four reference ROMs
use five 5-sample curves as the fallback.

**Fallback extraction.** Read the fallback from the corresponding stock image at the addresses in
the Ghidra table. The base is `0xA0000000`, so the file offset is `address - 0xA0000000`.
Each of the five records occupies 12 bytes. Read `M` at `+0`, **little-endian** `V0` at `+2`,
little-endian `dV` at `+4`, and the levels at `+6` for `M` bytes. All four fallback tables match
byte for byte. Each row spans 3400–4200 mV in 200 mV steps. As a cross-check, the strongest
fallback row gives a wire byte of `0x54` at 3400 mV and `0x1F` at 4200 mV. Stock reports missing
or rejected calibration outside service mode before taking the fallback if the error is allowed
to return. FW89 logs the fallback and continues. The original calibration is only read, and
the fallback data is taken from the build's fullflash.

### Strength, voltage and temperature

- With `N` usable curves, the strength step is the integer quotient `S = floor(100/N)`. This is the
  stock division result despite the divisor appearing first in its ARM helper call. A request below
  `S` stops the motor. Select curve 0 initially. Advance at each threshold `k*S + floor(S/2)` for `k
  = 1..N-1` that is at or below the request. For five curves the motor starts at 20 on curve 0, and
  the curve advances at 30, 50, 70 and 90. Requests of 90 or higher select the strongest curve,
  including byte inputs above 100 to the stock test command. This quantization occurs before voltage
  compensation and PMIC encoding.
- Use the board temperature for stock `GetAkku(3,3)` and battery mV for `GetAkku(0,3)`. Stock allows
  the temperature code inclusively from `0x0A46` to `0x0CD0` (2630–3280 in tenths of a kelvin on the
  stock's scale, approximately −10 to +55 °C), and the battery reading up to and including `0x10CC`
  (4300 mV). Outside either bound it rejects the request and stops an active motor. Stock checks
  these on level requests. In FW89 invalid or unavailable measurements fail the request without
  energizing the motor. See the channel mapping and units in
  [battery.md](battery.md#facts-the-board-temperature-amc-channel-3) and the SGOLD conversion in
  [sgold-s66-charging.md](sgold-s66-charging.md).
- EL71, E71 and S75 first consult their power-budget state. Stock proceeds if the availability query
  succeeds or its reason byte is 3, the already-active case. A refusal exits before the temperature
  and voltage checks and does not issue a new write. The SGOLD S66 controller starts directly with
  temperature. FW89's admission policy is powerd's ([FW89 runtime](#fw89-runtime)); an explicit stop
  is always permitted.
- Clamp battery mV to the selected curve's first and last knots. Choose the first segment
  whose upper knot `Vhi` is at or above the clamped voltage `V`, with lower knot `Vlo` and
  samples `Llo`, `Lhi`. The level is `Llo - floor((V - Vlo) * (Llo - Lhi) / (Vhi - Vlo))`.
  The stock takes the product as unsigned 16-bit before division. The observed curves fit
  that arithmetic. FW89 uses a wide intermediate and rejects invalid curve data at ingestion.
  Apply the separate `84/100` truncation only after interpolation. With a synthetic row
  `(3400 mV, step 200 mV, levels 60 and 40)`, a reading of 3500 mV yields level 50 and
  `47 = 2A`.

## FW89

- The vibrator has one owner, `powerd`. Writes go through the SGOLD2 PMIC lock and transport in
  `hal/src/pmic/pmic.c` or the SGOLD phones' I²C v1 path and bus lock in
  `hal/src/i2c/sgold_light.c`. On a RAM boot `hal/src/pmic/pmic_allow.c` limits the register and its
  value range. There must be no second shadow of `0x07`.
- `SetVibraStatus` on EL71 is a profile-setting operation (`VL_VIBRATION`), while `SetVibration`
  drives the motor. FW89 keeps the same distinction: requests to `powerd` drive the motor and ignore
  any profile preference.
- The stock's test commands (BFC class `0x1B`): command 1 requests strength 0, command 2 requests
  100, and command 3 takes a byte strength. They apply a level and report success.
- SRT `0xFFF1` is a timed vibration note at strength 100 (subject to stock event policy). SRT
  cancels the previous motor note on the next event, end or explicit stop. The SGOLD2 rhythm-sync
  player uses type `0xFE` for a vibrator event with a separate byte strength, under the appropriate
  target and mute checks. See [SRT facts 16–18](srt.md#playback).
- A PMIC register trace verifies the bus behaviour only. The physical motor's output, quiet stop and
  full-strength behaviour still need handset testing.

### FW89 runtime

`powerd` owns the motor (`services/powerd/src/vibration.c`). It reads the battery and the temperature
when a request comes, then a thread of its own, `vibra`, starts and stops the motor. The thread runs
just above powerd's others and sleeps between the edges, so a sample, a charging check or a log line
of powerd's doesn't hold up a stop. Start and stop are absolute times on the system tick (10 ms): a pulse
starts at the first tick after the readings, at most 10 ms later, and lasts as long as asked.

A successful request replaces the previous one; a cancellation from another bus endpoint has no effect.
A failed write ends the vibration with a zero write, repeated every 50 ms until it works. Shutdown
prevents new starts and attempts a final stop. The power policy on SGOLD2 declines starts in
charge-only mode and during the empty-battery countdown. This is FW89 policy. The stock power-budget
resource manager is not reproduced. SGOLD's powerd declines starts only while it has no battery
reading.

Every request passes [the limit](#the-limit) there, whoever sends it. A MIDlet's carry
`POWERD_VIBRATE_JAVA` and follow the stock's rules, below. Calls, messages and alarms name one of the
stock's [patterns](#stock-alert-patterns) (`POWERD_VIBRATE_PATTERN`); while one plays, any other kind of
request gets `-EBUSY`.

Apps vibrate with `fw89_app_vibrate()` (sdk/include/fw89/app.h). To try the motor by hand:
- the Developer app's vibration page: weak (30, 500 ms), medium (60, 500 ms), strong (100, 500 ms),
  long (100, 3000 ms), 20, 50 and 100 ms at strength 100, what a MIDlet's 100 and 500 ms give, and the
  stock's own test (1 s on, 1 s off for 10 s; SGOLD: the pattern the phone rings with). Each row then shows the motor's drive, the value written to `0x47`, of 84. Leaving the page stops
  the motor;
- `fw89 powerd vibrate STRENGTH MS` on the console (strength 0-100, or a pattern's number + 512).

A debug build logs each request: strength, length and drive.

### The limit

The motor never runs longer without a pause, with a larger share of on time or with a stronger drive
than the phone's stock drives it for the same kind of event. `vibration.c` is the only place that switches
it on, and holds every request to this:

| Request | EL71, E71, S75, S68 | SGOLD | From |
|---|---|---|---|
| A stock pattern | as the stock plays it | as the stock plays it | [the patterns](#stock-alert-patterns) |
| A MIDlet's | 10 ms on, 10 off | 240 on, 60 off | [the same MIDlet](#the-same-midlet-on-both) |
| Anything else: `fw89_app_vibrate()`, SRT notes, the Developer app | 500 on, 500 off | 240 on, 130 off | the built-in effect (EL71 A082F69C, E71 A0827568, S75 A04174E4, S68 A03DC18C); the S66's ring, whose longest run at full drive is shorter and whose shortest pause is 125 ms |

- **The pause belongs to the motor, not to the request.** After each run the motor rests, counted from
  the end of the write that stops it, and no request shortens the rest. A run that a
  request ends between two ticks counts to the tick's end, as the clock tells no better. A request that ends or replaces a rhythm, from whatever sender, waits until
  the motor has rested in that rhythm's own share of on and off time. Inside a pattern the stock's own
  pauses count (9 ms between two rounds).
- **A pattern the phone doesn't offer** (a setting restored from another phone's backup) plays as the
  one the phone rings with, and in an image without the stock's patterns as a plain request.
- "Until cancelled" ends after 60 s.
- **What rings is asked for anew** every 2 s for the next 5 s, so the motor stops if the UI hangs.
- **If the motor's thread hangs,** a second thread, `vibguard`, switches the motor off 250 ms after the
  run should have ended, and again every 250 ms as long as nobody else does.
- **After a crash or a hang of the phone** the crash report's first step switches the motor off
  (`hal_vibra_panic_off()`), and so does every start. If that write fails too, the PMIC's watchdog switches
  the phone off, 10 s for the report and about 3 s later ([watchdog.md](watchdog.md)).

The stock has none of the last three. Only its two players, the rhythm player (`SndPly_RS_VibraOff`
A06E53FE) and the SRT player (`SndPly_SRT_RingerAndVibraOff` A06E5F30), and the test commands
(`vibra_test_on` A0512422 and its neighbours) call `SetVibration` (EL71); no exit or switch-off path
writes the register. A motor that is on when the stock crashes or hangs runs until the restart writes the PMIC's start image or the PMIC's watchdog
switches the phone off, about 3 s after its last toggle.

Read-only checks with `eelite_find` and `vibra_parse` found ten usable curves in EL71 v45,
E71 v45, S75 v40, S68 v52, S66 v34 and S65 v58. At a synthetic 3800 mV, 3000 dK and
strength 100 the calculated drive byte was `48` on that E71 and `4E` on the other five.
These are sample checks, never model defaults. See [powerd](../powerd.md) for requests.

### The same MIDlet on both

`test/java/vibra.jar` (`test/java/midlets/vibra`) calls every vibrator interface with the same lengths,
on the stock and on FW89. The stock's register `0x47`, in the emulator with nothing plugged in:

| | SGOLD2 (EL71 v45, S75 v40, S68 v52) | SGOLD (S66 v34, S65 v58) |
|---|---|---|
| `Display.vibrate(ms)` | yes | yes |
| `com.siemens.mp.game.Vibrator` | no such class | `triggerVibrator(ms)` as `Display.vibrate`; `startVibrator()` until `stopVibrator()` |
| `com.nokia.mid.ui.DeviceControl`, Samsung's and Motorola's classes | no such class | no such class |
| Strength | 100 | 100 |
| Motor | on 9.2 ms, off 9.2 ms (2 and 2 stock ticks) | on 244.6 ms, off 64.6 ms (53 and 14 ticks) |
| Length | whole steps of 60 ms: 60 × ⌊ms / 60⌋, less about 4 ms | the same steps |
| Under 60 ms | nothing (a blip of 0.5 ms) | nothing (2–6 ms) |
| Another call meanwhile | takes over with its own length, the beat goes on | stops for 5 ms, begins with a new pulse |
| `vibrate(0)` meanwhile | no effect | stops |

The motor's time in milliseconds, for a request of:

| | 50 | 100 | 200 | 500 | 1000 |
|---|---|---|---|---|---|
| SGOLD2 stock, first start to last stop | 0.5 | 56 | 175 | 471 | 951 |
| SGOLD2 stock, motor on | 0.5 | 28 | 92 | 238 | 478 |
| FW89 SGOLD2, motor on | 0 | 30 | 90 | 240 | 480 |
| S66 stock, motor on | 2 | 58 | 178 | 413 | about 770 |
| FW89 SGOLD, motor on | 0 | 60 | 180 | 420 | 780 |

The beat comes from the effect the stock's Java loops: motor 100 at once, a light, end (EL71 A0216FF7,
S75 v40 A103655F, S75 v47 A103416F, E71 A022279B, S68 A0DB4A8B). Its end stops the motor and the loop
starts it again two ticks later, until the player's stop timer runs out. In the EL71:
`NativeEffectProxy_playSimpleEffect` A0B6F68C, `jnf_effect_SetPlayParams` A0B6EFA0 (repeat, delay,
duration), `SoundAE_PlayEffectSwitchOn` A05A4890, `rs_play_vibra_light_event` A06E554E,
`Obs_StartNextLoop` A0CDBD70, `Obs_StartStopTimeTimer` A0CDF9C4. The player's function
begins with the same instructions in the S75 v40 (A0310B5A) and v47 (A031127E).

The Vibration setting doesn't matter to a MIDlet (S75 v40: with Vibration off the motor runs the same).
What is plugged in does: see [the accessory lock](#accessory-lock). The calls return `true` in every
case, also when the motor stays off. Whether the stock vibrates for a MIDlet during a call isn't known.

FW89 does the same with its 10 ms tick: 10 ms on and off on SGOLD2, 240 and 60 ms on SGOLD, and
`vibrate(0)` does nothing on SGOLD2 and stops the motor on SGOLD. Leaving or closing the MIDlet always
stops it. It differs in these points:

- The vendor classes the stock lacks exist and vibrate in the phone's beat, Nokia's and Samsung's at the
  strength given.
- On SGOLD a stock vibration that replaces another may end later than its own length (500 ms, then
  100 after 200: at 458 ms). FW89's ends by its own length.

### Stock alert patterns

The EL71, E71 and S75 stocks name six effects, Standard, Chopper, Ufo, Shock, Mosquito and Train.
The stock tables have eight entries of `0x24` bytes, with the six `.seff` entries starting at
index 2. The entry's first byte is the ID, followed by the filename. Their table bases are
EL71 `A082F57C` (`GetVibraLightPattern` at `A05AF8AC`), E71 `A0827448`, and S75 `A0416BA8`.
The preserved EL71 configuration files under `Config/Vibra&Light/Patterns/` start with `SEFF`
and contain consecutive eight-byte records. The vibration records use a big-endian 32-bit
relative delay in milliseconds at `+0`, a big-endian 16-bit field at `+4` (passed as duration
for light records), type `0xFE` at `+6`, and requested strength at `+7`. Zero strength stops the
motor. Types `0x00..0x0F` address lights. Type `0xFF` ends playback and stops the vibrator.
The parser, timer and stop functions are `rs_parse_event` `A06E54A2`, `rs_on_event_timer`
`A06E55F0` and `rs_stop` `A06E5438` in EL71. The timer loads the next relative delay after
applying the current event. The baseband tick is `60/13` ms, with the stock converting a
millisecond delay by `floor(delay * 13 / 60)`.

The six files are the same, byte for byte, on the EL71, E71, S75 and S68. The player repeats a pattern
until it is stopped: the first step gets a tick more, and the motor is off for two ticks (9.2 ms) between
two rounds, while it starts again. Measured on register `0x47` (EL71 v45, E71 v45, S75 v40, S68 v52):

| Number | Name (menu) | One round | Longest run |
|---|---|---|---|
| 2 | Standard | 503 ms on, 9 off | 503 ms |
| 3 | Chopper (Helicopter) | 402 on, 9 off | 402 |
| 4 | Ufo | 314 on, 9 off | 314 |
| 5 | Shock | 1200 on, 9 off | 1200 (the first 1998) |
| 6 | Mosquito | 88 on, 9 off | 88 |
| 7 | Train | 720 on, 9 off | 720 |

The strength changes inside a run. **Which event plays which:** each event has a purpose with a setting of its
own (table EL71 A082F2DC, 17 entries of `0x14` bytes: calls 0, waiting calls 3, SMS 5, alarm `0xD`,
organizer alarm `0xE`, which follows the alarm's, missed events `0x2B`, start `0x1E`, switch-off `0x1F`, low
battery 4). The factory's choices are in `/Default/PD/vibralight.pd`, the same on the four phones: calls
Standard, waiting calls and SMS Chopper, the alarm Mosquito. The stock's menu plays a pattern for 5 s as a
sample (`VL_OnDemoTimer`, `0x1388`).

**How long:** a call's and an alarm's repeat as long as it rings. A message's lasts as long as its tone may,
a setting of 1 to 99 s with 5 s as the factory's (`GetAudioMessagesDuration` EL71 A06414D2, events A0842050):
5.06 s measured on the EL71, 9.0 s on an S75 set to 9. With a charger or a cable in none plays
(`vibra_accessory_locked`, [the accessory lock](#accessory-lock)). With the ringtones switched off (held
`*`, S75) calls and messages vibrate as before. How a second call vibrates during a call isn't known; its setting is Chopper. FW89 gives
one 400 ms pulse for it, for a call lost and for an alarm during a call.

**Lights:** a file's records of the types `0x00` to `0x0F` switch the lights through `SetIllumination`.
FW89 leaves them out.

**The stock's test** (service menu, `VibraTest`): 1000 ms on and 1000 off at 100, for 10 s (`0x2710`): EL71
A0893410, E71 A0889BA4, S75 A0441524, S68 A04130A4.

**With an SRT ringtone** the two players know nothing of each other: both write the register, and the last
write counts. In FW89 the chosen pattern plays and the ringtone's vibration notes are refused meanwhile.
They are heard as the pattern alone, with no more on time than it has.

### SGOLD vibration tunes

The SGOLD stocks vibrate with iMelody texts (tones 31 to 43 of the tone table, `SAE_T_Prv_GetMelody` S66 v34
A0B386F8), at 120 beats a minute in style S1. A note's strength comes from its name alone, not its octave:
(pitch · 100 − 34500) / 306, cut to 0 to 100, with the pitches 345, 365, 387, 410, 435, 460, 488, 517, 547, 580,
615, 651 for c to b (A0C205EC, A13EAB74, constants A0A254C8). A note below the calibration's lowest level (100 by its number of levels)
is a pause. A round ends a tick late. The texts of the three below are the same in all 21 dumps looked at.

| Tone | FW89's number, name | One round | On | Rings on |
|---|---|---|---|---|
| 37 | 10, "Double pulses" | 249 on, 60 off, 60 on, 65 off | 71 % | SL65, CF75 |
| 38 | 9, "Rising" | 249 on, 125 off, 748 on, 254 off | 73 % | S66, ME75 |
| 41 | 8, "Even pulses" | 498 on, 503 off | 50 % | S65, C65, C75, CX75, SP65 |

At full drive tone 38 runs for 125 ms at most. A text message plays the same tune as a call, for 2.3 s (S66,
ME75) to 2.5 s (S65, C65). The C72, CX65, M75 and SK65 didn't vibrate in the dumps tried (a setting), and the
C6V, CX70 and M65 couldn't be tried in the emulator; FW89 rings with tone 41 there, the gentlest.

The S66 has a list "Off" and six tunes (43 and 36 to 40; A14449CA, `A144491A` maps the choice to the tone,
the menu entry's pointer is at A0B84AA0), which plays the tune under the focus for 3 s (`0xBB8`), but its
Audio Settings show only "Vibrating Alert", on or off. Its service
menu's test (`VibraTest_Open` A1581D30) plays tone 43 for 10 s.

### Event by event

What vibrates, at the first start's settings. In every row the stock's rhythm is also FW89's, which counts in
10 ms ticks.

| | EL71, E71, S75, S68: stock | FW89 | SGOLD: stock | FW89 |
|---|---|---|---|---|
| Call | Standard, while it rings | the same | the phone's tune, while it rings | the same |
| Message | Chopper, 5 s | the same | the phone's tune, 2.3 to 2.5 s | the same tune, 2.3 s |
| Alarm, reminder | Mosquito, while it rings | the same | not measured | the phone's tune, while it rings |
| Second call, lost call, alarm in a call | not measured | one pulse of 400 ms | not measured | 240 ms, 130 off, 160 ms |
| A sample in the settings | 5 s | one round | S66: 3 s | one round |
| The service menu's test | 1 s on, 1 s off, 10 s | the same, in Developer | S66: tone 43, 10 s | the phone's tune, 10 s |
| A MIDlet | 9 ms on, 9 off | 10 on, 10 off | 245 on, 65 off | 240 on, 60 off |

### Choosing in FW89

Settings › Sound has a pattern for calls and one for SMS, Alarm settings one for alarms and reminders
([ui](../ui/README.md#sound-profiles)). They start as the factory's choices above. An SGOLD phone rings
with its stock's tune for all three, and offers another only if its longest run and its share of on time are
no larger than that tune's (`vibration_offered()`): the S66 and ME75 all three, every other phone its own alone.

The patterns are read from the user's own fullflash when the image is built (`tools/re/vibra_patterns.py`,
found by their SHA-256) into `gen/fw89_vibra_patterns.h`, which is never committed. Without them the build warns
and names what is missing, and the phone vibrates in plain pulses.
[Stock tick](clocks.md)

## Ghidra references

Addresses are even function-entry addresses as displayed by Ghidra. The SGOLD2 control and
parser functions are Thumb, the S66 equivalents ARM. `PASIC_SetVibra` is ARM in all four
programs. Locations are relative to `/workspace/ghidra-projects`. Clean S66 v34 (`ef21751c6f715f57`)
differs from the p11 dump only outside the code and tables cited here.

| Phone | Project · program | Input fingerprint (SHA-256 prefix) |
|---|---|---|
| EL71 v45 | `es89/EL71.gpr` · `/EL71` (`EL71_2022-01-29_22-45-49.bin`) | `0c042e2956c600a9` |
| S75 v47 | `S75v47/S75v47.gpr` · `/rSIEMENS_S75_v47_clean.bin` | `89a5f6b7298f7aad` |
| E71 v45 | `E71/E71.gpr` · `/E71v45.bin` | `39a9e1edf510b1f8` |
| S66 (Cingular p11) | `S66/S66.gpr` · `/s66.bin` (Cingular p11) | `c965c3c0dee4e2fe` |

| Symbol or evidence | EL71 v45 | S75 v47 | E71 v45 | S66 p11 |
|---|---|---|---|---|
| `PASIC_SetVibra` | `A04FBC84` | `A01F3214` | `A04F64DC` | `A1007CAC` |
| `SetVibration` | `A04B3D92` | `A01B0CC6` | `A04AD9CA` | `A14A1AC4` |
| `vibra_interpolate_level` | `A04B3CEC` | `A01B0C20` | `A04AD924` | `A14A19F4` |
| `vibra_parse_calibration` | `A04B3F20` | `A01B0E54` | `A04ADB58` | `A14A1CB4` |
| `vibra_init` | `A04B3F9A` | `A01B0ECE` | `A04ADBD2` | `A14A1D74` |
| `vibra_pasic_write_complete` | `A04B410A` | `A01B103E` | `A04ADD42` | `A14A1F0C` |
| PASIC I²C transport | `pasic_i2c_transfer` `A057D920` | `pasic_transfer` `A0262060` | `pasic_i2c_transfer` `A057C9B0` | `pasic_write_reg` `A10BEB70` |
| Fallback table, 5 × 12 bytes | `A08110B0` | `A03F8C68` | `A080A638` | `A0C1CFDE` |
| Board temperature lower bound and battery upper bound | literals `A04B40E0`, `A04B40E4` | literals `A01B1014`, `A01B1018` | literals `A04ADD18`, `A04ADD1C` | immediate compares in `SetVibration` |
| BFC test command registration | `vibra_register_test_commands` `A05123D8` | `vibra_register_test_commands` `A0206E6C` | `vibra_register_test_commands` `A050C918` | in `vibra_init` |
| SRT `srt_play_note` and `srt_stop_outputs` | `A06E638A`, `A06E5F30` | `A03120BA`, `A0311C60` | `A06DA1BA`, `A06D9D60` | `A1168744`, `A1168128` |
| `rs_play_vibra_light_event` | `A06E554E` | `A031127E` | `A06D937E` | see S66 rhythm-sync call sites above |
| PMIC selector (rail unverified): `PASIC_SetVoltage` case `0x10`, the `07` bit-0 handler (switch entry `A04FB3E4` / `A04F5C90`) | `A04FB25C` | `A01F20DC` | `A04F5AB4` | `A1006D40` |

The EL71 power-budget call at `A04B3DE2` leads through a veneer to `A01A5404`. S75 uses `A01AA350`
and E71 uses a veneer at `A07F8208`. EL71 `pasic_i2c_completion` handles `0x70` at `A057D884` by
calling the registered motor completion function (tag compare at `A057D010`). The S66 BFC handler
entries for level, on and off are `A15ED79C`, `A15ED7CC`, `A15ED7FC`. The matching EL71 entries are
`A0512402`, `A0512422`, `A0512442`, the S75 entries `A0206E96`, `A0206EB6`, `A0206ED6`, and the E71
entries `A050C942`, `A050C962`, `A050C982`. These cross-references establish the distinction between
low-level drive and user strength.

### Cross-checks and limits of verification

Run `python3 tools/re/vibra.py --check` with the `FW89_FULLFLASH_<PHONE>` variables set
to verify the writer anchor and the fallback digest and endpoints. The ARM writer was
found once per checked stock. Use this anchor with `tools/re/ff_find.py`,
then verify the scale and the `0x118`/`0x80` case immediately above the match in Ghidra.

```sh
python3 tools/re/ff_find.py "$STOCK:0xa0000000" -- \
    0xe3a03070 0xe58d3000 0xe3a03001 0xe3a00000 0xe1a02004 0xe3a01047
```

The `mov r1,#0x47` instruction is at `A04FAE98` in EL71 v41, `A04F5210` in the alternate `e71.bin`,
`A01F32C0` in S75 v47, `A01F179C` in S75 v40, `A01F33C8` in S75 v52, and `A1007D20` in clean S66 v34
and both Cingular dumps. The additional S66 dumps in `fullflashes-untracked/benqt/S66` have it at
`A09F126C` (generic dump) and `A12F8164` (Movistar). This check covers the low-level register
writer. Before adding a firmware version to FW89, use the [stock-analysis
workflow](../stock-analysis.md) to check the detected ID handling, supply bit and writer against the
board data.

Boot traces with `tools/emu/emu.py start NAME --device siemens-MODEL --flash STOCK --trace-io PMIC
--trace-time --sim virtual` confirm `07 = 09` on EL71 v45 (0.317 s), E71 v45 (0.319 s), S75 v47
(0.188 s) and S66 v34 (0.154 s). They also confirm `47 = 00` in the startup burst on S75 and S66,
and the E71 and S66 `07 = 0D` boost transition. Turning Vibration on under E71 Profiles changed
the setting without a `0x47` write. A MIDlet's pulses and the accessory lock are measured (above); the
other guards come from static stock analysis. An incoming alert and the motor's physical behavior
remain to be verified.

### Details of the stock routines

On EL71, the below-step branch in `SetVibration` (A04B3D92) precedes even
the budget query. The voltage guard and `vibra_interpolate_level` (A04B3CEC) each query
`GetAkku(0,3)`. FW89 uses one fresh reading for both so the voltage it interpolates is
the voltage it admitted. The EL71 parser at A04B3F20 skips to offset 10 and reads both
voltage fields high byte first. A04B3F9A copies five 12-byte records on fallback.
The normal output of A04FBC84 is bounded by 84. FW89 excludes the separate 280 command.

The 60-byte ROM fallback has SHA-256
`c3e8070ac6d090de2e10c40d294ba756e523f1a53320e0d2f0725fc1915a88f1`.
Additional byte matches (table, writer's register instruction) are S75 v40
`A03F9558` / `A01F179C`, S68 v52 `A03BD798` / `A01B5C74` and S65 v58
`A1311E64` / `A125910C`. For the S68 motor connector see [board fact 55](board-s68.md). The S65
match is binary evidence only. The build checks the table digest before converting the records to
the same format as block 147. Missing ROM data leaves only handset calibration available.

### Accessory lock

The guard before a stock motor note is an **accessory lock**. In the EL71 both `rs_play_vibra_light_event` at
A06E556E and `srt_play_note` at A06E63DA call the Thumb wrapper `vibra_accessory_locked` at
A04B32AA. Its BLX at A04B32AC forwards the result of `acc_vibra_locked` at A0544C30. That function
checks the connected accessory list at A8E26FD4 under its mutex against 28 IDs at A081F828. A match
returns one and suppresses the note. The accessory diagnostic `acc_format_list_and_vibra_lock` at
A0544EF0 lists the devices and calls the same check at A0544F6C to decide whether to report “Vibra
locked”. This gate is separate from profile selection and from the temperature and voltage checks in
`SetVibration`.

The IDs, by the names A0544728 gives them:

| IDs | Accessory |
|---|---|
| 0x01–0x0B | car kits |
| 0x0C, 0x0D | desktop charger, standard charger |
| 0x0E–0x11 | data cable, USB-RS232 cable, USB cable |
| 0x13, 0x1E, 0x21, 0x45 | no name |
| the others | clip-on flash, TTY, Java device, FM radio, MP3 player, Mobile Music Set |

The headsets and the music cable (0x14, 0x15, 0x20) are not among them. In the emulator a MIDlet's
vibration on the S75 v40 leaves the motor off with the data cable, the USB cable, the desktop charger and
the music set, and runs it with either headset. A plain charger plugged into the running phone turns
it off too. The S66 v34 leaves the motor off with the data cable and with the plain charger.

**The SGOLD stocks have the same lock with their own numbers.** `SndPly_RS_VibraOn` (S66v34 A0A24E44)
asks FUN_A12FB1B4, which checks the connected accessories against 25 IDs at A15A2384: 0x01–0x10,
0x13–0x16 and 0x19–0x1D. By the names at A12FB408 (the switch at A12FB2F4) those are the car kits, the
desktop and standard charger (0x0B, 0x0C), the data cables (0x0D–0x0F), the clip-on flash, TTY, Java
device, FM radio, MP3 player and boot box. Not among them are the headsets (0x11 mono, 0x12 stereo), the
EMO device (0x17) and the Clip-It LED (0x18). All 16 stocks have the same 25 bytes. FW89 doesn't tell
the last two or an unknown accessory from a cable, so there the motor stays off where the stock's runs.

FW89 keeps the lock for MIDlets, calls, messages, alarms and ringtones: with a charger, and with what the connector's code names a
cable or another accessory but no headset (`accessory_vibra_locked()`,
`platform/accessory/accessory.c`, `accessory_sgold.c`). `fw89_app_vibrate()` and the Developer app have no lock.

### Emulator verification

`test/emu/vibration_test.py` (EL71, E71, S75, S68, S66) checks the register trace: drive zero at boot;
the list of patterns, which plays the one under the focus;
pulses of 20, 50, 100 and 200 ms no more than 4 ms too long; a replacement at a different strength,
a backlight change during it and a cancellation after the replaced deadline; each of the
stock's patterns and its own test, run by run, against the files in the fullflash; the MIDlet's seven
lengths, pulse by pulse, while it draws without a pause and a thread of it computes; and that a crash
stops the motor. `test/host/powerd/test_vibration.c` tries to break the limit with overlapping, repeated
and replaced requests of several senders and with a motor thread that hangs.

These checks establish the register
sequence and timing only. Motor response still needs handset testing.

## To test on a phone

The emulator shows what is written to the motor's register, not what the motor does with it.

- Settings › Sound › Call vibration: each pattern feels as the stock's of the same name, and moving on stops it.
- A call, a message and an alarm vibrate in the chosen pattern, and with a charger in not at all.
- Developer › Crash now while the motor runs: it stops at once.
- An SGOLD phone rings as with its stock.
