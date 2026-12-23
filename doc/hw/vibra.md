# Vibra on EL71, S75, E71 and S66

All four stocks drive the motor through the PASIC at I²C address `0x31`. The stock supply image is
installed at startup. A pulse consists of one drive-byte write and a later zero-byte write to
register `0x47`. Stock computes the drive byte from the requested strength, the handset's motor
calibration and the measured battery voltage. A software timer controls pulse duration.

## Hardware coverage

| Phone | Motor path | Stock startup and relevant differences |
|---|---|---|
| EL71 | PMIC VIBRA output `VDD_VIBRA` to slider connector X2201 pin 24. Diagram set p9/sheet13 and p14/sheet22. | `pasic_irq_init` seeds `07 = 09` in RAM; no startup code writes the `0x47` shadow, which stays zero. `pasic_init_registers` uses `07 = 01` for types 0 and 1. Stock wrote `07 = 09` in the boot trace with ID `85`. The board's backlight uses `14[2]` for boost. [EL71 board](board-el71.md) · [PMIC facts 24–28](pmic.md#vendor-and-turn-off-reason-task-h1) |
| S75 | `VDD_VIBRA` to two-contact connector XG2100 with RB548W V2100 clamping the output. Schematic p17/sheet21. | `PASIC_InitRegisterImage` seeds `07 = 09`, `47 = 00`. Both reach the bus in the startup image with ID `85`. The same motor writer handles the hardware-observed ST ID `25`. [S75 board](board-s75.md) · [PMIC stock writes](pmic-stock-writes.md) |
| E71 | PMIC D1300 `VIBRA` to `VDD_VIBRA` on XG2100, with RB548W V2100 and EMC components. Diagram set `TD_Repair_E71 Diagram Set_R1.0.pdf`, sheets 13 and 21. | `pasic_init_registers` uses `07 = 01` for types 0 and 1. The stock boot with ID `86` writes `07 = 09`, then `0D` for display boost. `07[2]` is shared with backlight. [E71 board, facts 2 and 11–12](board-e71.md) |
| S66 | Stock uses the PASIC's motor output through its SGOLD I²C v1 transport. The S66 connector mapping is unverified. | With ID `FC`, `07 = 09` and `47 = 00` are part of the startup image. Backlight boost changes `07` to `0D`, keeping bit 0 set. [S66 I²C trace](pmic-stock-writes.md#s66-diagnostic-light-subset) |

The four `PASIC_SetVibra` routines check a resource owner and their input. The register address,
drive conversion and transfer are independent of PMIC type, revision and handset HWID. For
EL71 and E71 the stock PMIC signatures `(ID & 0x87)` are `84`, `04`, `85`, `05`, `86`, `06`
(types 0–5), with a default type `0xF`. S75 recognizes the same signatures through `86`, with
`06` also taking the default. These signatures cover Dialog Mozart and ST Twigo4, including
the Dialog D1601AA (`86`) and the ST model-5 part (`25` on the owner's S75). S66's traced
`FC` is a Dialog model-4 part, revision 15. The S66 decoder maps masked `84` to its local type 0,
`04` to type 1 and all other signatures to type 2 (`pasic_i2c_completion` `A10BE218`, tag 3).
Its local type 2 is the fallback and is distinct from SGOLD2's type numbering. The runtime motor
writer has the same behavior on all these branches. Preserve stock PMIC identification and startup
handling for each board. Allow the common motor path for compatible PMICs across board revisions,
including replacements with a stock-supported register map. [PMIC identification](pmic.md#vendor-and-turn-off-reason-task-h1)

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
hardware evidence before use. The stock takes the input comparison as signed. FW89's normal
level interface should constrain its domain explicitly to `0..100`.

For ordering, stock submits one transfer with completion tag `0x70`. The asynchronous completion
updates the status for the resource-4 owner. The helper can also use a direct polled write when
the bus is in polled mode. In either case, the hardware transaction is a single byte to `0x47`.
FW89 can use a synchronous, serialized PMIC write. Propagate a transfer error and keep a failed
stop distinct from a confirmed stop. PASIC ownership IDs, completion tags and the status values
used by stock callers have no representation on the wire.

## Calibration and admission

### EELITE block 147 (`0x93`)

Read the original handset's preserved EELITE with `platform/power/eelite.h`. The offsets below
are from the start of the fullflash. The format is the block **payload**, after removal of any
storage framing by the EELITE reader. The sample blocks in all four phones are outer version 0,
150 bytes. The stock parser tests the payload fields below. The outer version and size are sample
observations, so they do not by themselves determine whether the payload is usable.

| Phones | EELITE flash offset / size |
|---|---|
| EL71, E71, S68 | `0x00040000 / 0x40000` |
| S75 | `0x00040000 / 0x20000` |
| S66, S65 | `0x00FE0000 / 0x20000` |

| Payload offset | Meaning |
|---|---|
| `0` | Format byte. Stock accepts 0 or 1. This byte is stored and is not used to select a different drive path in EL71. |
| `1` | Number of strength curves `N`, accepted range 1–10. |
| `2..9` | Skipped. |
| `10` onward | `N` consecutive variable-length curves, starting with the lowest usable strength. |

Each curve is a byte count `M`, an unsigned **big-endian** 16-bit minimum voltage `V0` in mV,
an unsigned **big-endian** 16-bit voltage step `dV` in mV, then `M` one-byte compensated levels.
The next curve begins `5 + M` bytes after this one. Only the declared `N` curves are consumed.
Stock checks `M ≤ 5` at parse time, and its parser offset is byte-sized. When interpolating it
tests that the selected adjacent levels are non-increasing and their voltage interval is positive,
but this test only raises a pickoff: if the error is allowed to return, the formula runs anyway. FW89 needs bounds checks before reading
and copying, at least two samples per interpolated curve, a positive `dV`, an in-range last knot,
and all levels in `0..100`. Reject an unusable curve set as a unit. The observed calibrated curves
use 2 or 4 samples. All four reference ROMs use five 5-sample curves as the fallback.

**Fallback extraction.** Read the fallback from the corresponding stock image at the addresses in
the Ghidra table. The base is `0xA0000000`, so the file offset is `address - 0xA0000000`.
Each of the five records occupies 12 bytes. Read `M` at `+0`, **little-endian** `V0` at `+2`,
little-endian `dV` at `+4`, and the levels at `+6` for `M` bytes. All four fallback tables match
byte for byte. Each row spans 3400–4200 mV in 200 mV steps. As a cross-check, the strongest
fallback row gives a wire byte of `0x54` at 3400 mV and `0x1F` at 4200 mV. Stock reports missing
or rejected calibration outside service mode before taking the fallback if the error is allowed
to return. FW89 can report the fallback and continue. Keep original calibration read-only and
derive accepted fallback data from the input fullflash.

### Strength, voltage and temperature

- With `N` usable curves, the strength step is the integer quotient `S = floor(100/N)`. This is
  the stock division result despite the divisor appearing first in its ARM helper call. A
  request below `S` stops the motor. Select curve 0 initially. Advance at each threshold
  `k*S + floor(S/2)` for `k = 1..N-1` that is at or below the request. For five curves the
  motor starts at 20 on curve 0, and the curve advances at 30, 50, 70 and 90. Requests of 90 or higher select the strongest
  curve, including byte inputs above 100 to the stock test command. This quantization occurs
  before voltage compensation and PMIC encoding.
- Use the board temperature for stock `GetAkku(3,3)` and battery mV for `GetAkku(0,3)`.
  Stock allows the temperature code inclusively from `0x0A46` to `0x0CD0`
  (2630–3280 in tenths of a kelvin on the stock's scale, approximately −10 to +55 °C), and
  the battery reading up to and including `0x10CC` (4300 mV). Outside either bound it rejects
  the request and stops an active motor. Stock checks these on level requests. In FW89,
  invalid or unavailable measurements should fail admission without energizing the motor.
  See the channel mapping and units in [battery.md](battery.md#facts-the-board-temperature-amc-channel-3)
  and the SGOLD conversion in [sgold-s66-charging.md](sgold-s66-charging.md).
- EL71, E71 and S75 first consult their power-budget state. Stock proceeds if the availability
  query succeeds or its reason byte is 3, the already-active case. A refusal exits before
  the temperature and voltage checks and does not issue a new write. The SGOLD S66 controller
  starts directly with temperature. In FW89, carry this admission decision in the power
  service alongside other loads, with an explicit stop always permitted.
- Clamp battery mV to the selected curve's first and last knots. Choose the first segment
  whose upper knot `Vhi` is at or above the clamped voltage `V`, with lower knot `Vlo` and
  samples `Llo`, `Lhi`. The level is `Llo - floor((V - Vlo) * (Llo - Lhi) / (Vhi - Vlo))`.
  The stock takes the product as unsigned 16-bit before division. The observed curves fit
  that arithmetic. Use a wide intermediate and reject invalid curve data at ingestion.
  Apply the separate `84/100` truncation only after interpolation. With a synthetic row
  `(3400 mV, step 200 mV, levels 60 and 40)`, a reading of 3500 mV yields level 50 and
  `47 = 2A`.

## Scheduling and FW89 integration

- Keep one vibrator owner in the FW89 services. Use the SGOLD2 PMIC lock and transport in
  `hal/src/pmic/pmic.c` and the S66 I²C v1 PMIC path and bus lock in `hal/src/i2c/sgold_light.c`.
  For RAM boot, account for the register and value range in `hal/src/pmic/pmic_allow.c` and
  keep S66 writes inside the existing restricted PMIC path. Avoid a second shadow of `0x07`.
- Arm a software deadline only for a successfully started pulse. Replace or cancel the old
  deadline when a new request takes ownership, so a stale timeout cannot stop a newer pulse.
  Stop on deadline, request cancellation and before shutdown. `SetVibraStatus` on EL71 is a
  profile-setting operation (`VL_VIBRATION`), while `SetVibration` drives the motor. Maintain
  the distinction in the user-facing API and connect the existing Java vibration hook in
  `services/java/src/midp.c` to the timed service.
- For stock test parity, BFC class `0x1B` command 1 requests strength 0, command 2 requests
  100, and command 3 takes a byte strength. These operations apply a level and report success.
  The normal timed-effect path belongs to the playback caller. SRT `0xFFF1` is a timed
  vibration note at strength 100 (subject to stock event policy). SRT cancels the previous
  motor note on the next event, end or explicit stop. The SGOLD2 rhythm-sync player uses type
  `0xFE` for a vibrator event with a separate byte strength, under the appropriate target
  and mute checks. Use the event duration for scheduling, including zero-level intervals.
  See [SRT facts 16–18](srt.md#playback).
- Verify the transport using a fake PMIC or the emulator. Check zero at initialization and
  stop, the exact data byte at calibration knots and midpoints, both onset thresholds and
  over-limit rejection, profile cancellation, overlap of timers and I²C failure recovery.
  Exercise `07 = 01`, `09` and `0D` with the backlight changing while a pulse is active.
  Include legacy, later and default PMIC identities and both EEPROM storage layouts. A PMIC
  register trace verifies the bus behavior. The physical motor's output, quiet stop and
  full-strength behavior still need handset testing.

### FW89 runtime

`powerd` owns one deadline on the monotonic clock. A successful pulse replaces the
previous one. A late cancellation from another bus endpoint has no effect. A failed
transfer triggers a zero write, with failed stops retried every 50 ms. Shutdown prevents
new starts and attempts a final stop. The power policy on SGOLD2 declines starts in
charge-only mode and during the empty-battery countdown. This is FW89 policy. The stock
power-budget resource manager is not reproduced.

Read-only checks with `eelite_find` and `vibra_parse` found ten usable curves in EL71 v45,
E71 v45, S75 v40, S68 v52, S66 v34 and S65 v58. At a synthetic 3800 mV, 3000 dK and
strength 100 the calculated drive byte was `48` on that E71 and `4E` on the other five.
These are sample checks, never model defaults. See [powerd](../powerd.md) for requests.

### Stock alert patterns

The EL71, E71 and S75 stocks name six effects, Standard, Chopper, Ufo, Shock, Mosquito and Train.
The stock tables have eight entries of `0x24` bytes, with the six `.seff` entries starting at
index 2. The entry's first byte is the ID, followed by the filename. Their table bases are
EL71 `A082F57C` (`GetVibraLightPattern` at `A05AF8AC`), E71 `A0827448`, and S75 `A0416BA8`.
The S66 v34 image lacks those six filenames. For its independently confirmed timed paths see
`srt_play_note` and the rhythm-sync motor calls at `A0A24E84`, `A0A24EC0`, `A0A251F8` and
`A0A25238`, and its stop call at `A0A24F40`.

The preserved EL71 configuration files under `Config/Vibra&Light/Patterns/` start with `SEFF`
and contain consecutive eight-byte records. The vibration records use a big-endian 32-bit
relative delay in milliseconds at `+0`, a big-endian 16-bit field at `+4` (passed as duration
for light records), type `0xFE` at `+6`, and requested strength at `+7`. Zero strength stops the
motor. Types `0x00..0x0F` address lights. Type `0xFF` ends playback and stops the vibrator.
The parser, timer and stop functions are `rs_parse_event` `A06E54A2`, `rs_on_event_timer`
`A06E55F0` and `rs_stop` `A06E5438` in EL71. The timer loads the next relative delay after
applying the current event. The baseband tick is `60/13` ms, with the stock converting a
millisecond delay by `floor(delay * 13 / 60)`. Load the preserved patterns from the input files
if reproducing the original alerts. Pulse playback itself only needs an ordered stream of
relative delays and strengths, and a stop on end or cancellation. [Stock tick](clocks.md)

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

The EL71 power-budget call at `A04B3DE2` leads through a veneer to `A01A5404`. S75 uses
`A01AA350` and E71 uses a veneer at `A07F8208`. EL71 `pasic_i2c_completion` handles `0x70` at
`A057D884` by calling the registered motor completion function (tag compare at `A057D010`). The S66 BFC handler entries for
level, on and off are `A15ED79C`, `A15ED7CC`, `A15ED7FC`. The matching EL71 entries are
`A0512402`, `A0512422`, `A0512442`, the S75 entries `A0206E96`, `A0206EB6`, `A0206ED6`,
and the E71 entries `A050C942`, `A050C962`, `A050C982`.
These cross-references establish the distinction between low-level drive and user strength.

### Cross-checks and limits of verification

Run `python3 tools/re/vibra.py --check` with the `FW89_FULLFLASH_<PHONE>` variables set
to verify the writer anchor and the fallback digest and endpoints. The ARM writer was
found once per checked stock. Use this anchor with `tools/re/ff_find.py`,
then verify the scale and the `0x118`/`0x80` case immediately above the match in Ghidra.

```sh
python3 tools/re/ff_find.py "$STOCK:0xa0000000" -- \
    0xe3a03070 0xe58d3000 0xe3a03001 0xe3a00000 0xe1a02004 0xe3a01047
```

The `mov r1,#0x47` instruction is at `A04FAE98` in EL71 v41, `A04F5210` in the alternate `e71.bin`, `A01F32C0` in S75 v47, `A01F179C` in
S75 v40, `A01F33C8` in S75 v52, and `A1007D20` in clean S66 v34 and both Cingular dumps.
The additional S66 dumps in `fullflashes-untracked/benqt/S66` have it at `A09F126C` (generic
dump) and `A12F8164` (Movistar). This check covers the low-level register writer. Before adding
new compatibility entries to FW89, use the [stock-analysis workflow](../stock-analysis.md) to
check the detected ID handling, supply bit and writer against the board data.

Boot traces with `tools/emu/emu.py start NAME --device siemens-MODEL --flash STOCK --trace-io PMIC
--trace-time --sim virtual` confirm `07 = 09` on EL71 v45 (0.317 s), E71 v45 (0.319 s), S75 v47
(0.188 s) and S66 v34 (0.154 s). They also confirm `47 = 00` in the startup burst on S75 and S66,
and the E71 and S66 `07 = 0D` boost transition. Turning Vibration on under E71 Profiles changed
the setting without a `0x47` write. Runtime pulse writes and the guards above come from static
stock analysis. An incoming alert and the motor's physical behavior remain to be verified.

### FW89 implementation checks

Rechecked the five routines from `PASIC_SetVibra` through `vibra_init` in the Ghidra
table above. On EL71, the below-step branch in `SetVibration` (A04B3D92) precedes even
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

### Accessory lock on EL71

The guard before a stock motor note is an **accessory lock**. Both
`rs_play_vibra_light_event` at A06E556E and `srt_play_note` at A06E63DA call the
Thumb wrapper `vibra_accessory_locked` at A04B32AA. Its BLX at A04B32AC forwards
the result of `acc_vibra_locked` at A0544C30.
That function checks the connected accessory list at A8E26FD4 under its mutex
against 28 IDs at A081F828. A match returns one and suppresses the note. The
accessory diagnostic `acc_format_list_and_vibra_lock` at A0544EF0 lists the devices
and calls the same check at A0544F6C to decide whether to report “Vibra locked”. This gate is separate from
profile selection and from the temperature and voltage checks in `SetVibration`.
FW89's [connector detection](accessory.md) classifies line levels into three
groups. The correspondence to the 28 stock IDs is unverified, so FW89 does not
yet apply this filter to SRT playback.

### Emulator verification

`test/emu/vibration_test.py` checks drive zero at boot, a 400 ms pulse, a replacement
at a different strength, a backlight PWM change during that pulse and explicit cancellation
after the replaced deadline. EL71, E71, S75 and S68 traces showed 406, 403, 403 and
405 ms respectively. All four wrote `3F` at strength 60, followed by `4E` (EL71, S75,
S68) or `47` (E71) at strength 100.

On S66 and S65 release images a temporary MIDlet called `Display.vibrate(400)`,
slept 800 ms, called Siemens `Vibrator.startVibrator()`, slept 500 ms and exited
without a stop. Register 47 showed zero at boot, a 397 ms (S66) or 391 ms (S65)
pulse and a second drive cleared on VM exit. These checks establish the register
sequence and timing only. Motor response still needs handset testing.
