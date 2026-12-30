# PMIC writes of the stock firmware

## Summary

The register names are the bsp's old ones ([pmic.md](pmic.md), "Register names").

Every value the stock firmware was seen writing to each D1094 register ([pmic.md](pmic.md)), per
phone (S75, EL71, S68), over a whole session: boot, idle with keys, the backlight fade, WAV playback
at every loudspeaker volume step, and switch-off. RAM-boot images may only make writes from this
table (D38): `hal/src/pmic/pmic_allow.c` lists the subset FW89 needs, `hal/i2c` refuses anything
else, and `test/emu/ramboot_test.py` checks every PMIC write in its traces against this table. Its
value columns are read by that test: two hex digits, `lo-hi` for every value in between, `lo-hi/2`
for every second one, `—` for none.

## How the traces were made

- **S-S75, S-EL71**: `tools/emu/emu.py start ramboot-trace-<board> --device siemens-<board>
  --flash <owner's fullflash> --trace-io PMIC --trace-time --sdcard <dir> --wav`, data cable. The
  card's `Music/` held a 20 s 440 Hz 44.1 kHz mono WAV, opened from the stock Media player
  (Options, Open..., the card's Music folder). Keys: the navigation keys at idle, 70 s idle (the
  backlight fades), then playback with volume down to the minimum and up to the maximum one step
  at a time (S75 over seven playbacks, EL71 three), Stop, and END held 5 s at idle with 40 s more
  traced. The PMIC trace line has no writer address.
- **S-S68**: the same session on the stock S68v52 (English
  language pack, `S68v52_en.bin`; `--device siemens-s68 --trace-io PMIC --trace-time --wav`). The
  S68 has no card: playback was the WAV "Lama Down" and a MIDI file from My stuff > Sounds in phone
  memory, the volume swept with the side keys (down to the minimum, then up one step at a time;
  presses past either end write nothing), END held 5 s for switch-off. A second short run went
  through Ringtones > Volume. A third run played WAVs written into a copy's FFS_0 /Sounds (44.1 kHz
  mono and stereo, 48 kHz mono, 16-bit PCM): 59 = 70 and 80, everything else as at 32 kHz (52 stays
  72 for stereo, 43 stays 00: the loudspeaker path is mono); the stock S68 does not open MP3. A
  fourth run started with `--accessory headset-stereo`: only the switch-on tune
  (`55=0C 43=22 53=9F`) and one system tone (`55=03 43=22 53=9E 40=1E`) reached the headset before
  the emulator's sleep stall ([emu gap](../emu-gaps/README.md#fixed-upstream));
  no headset playback, volume steps or 43 = 01. Not traced on the S68: headset playback, calls,
  ringing, vibra and charging. The vibra range below comes from the stock writer.
- **S-RF**: a network start on each stock phone, 60 s from
  power-on on the emulator's built-in cell (`emu.py start rfon-stock-<board>-cell --device
  siemens-<board> --flash <fullflash> --trace-io PMIC --trace-time`; EL71v45, S75v40, S68v52).
  All three registered (the idle screen shows "CC 001 NC 01", the EL71 and S75 with GPRS). The
  radio's rails are written once, the same on all three: `0B=12` at boot (EL71 0.270 s, S75 0.187
  s, S68 0.267 s; the S75 and S68 also `08=00` then), and `0B=12 08=01 0B=1A 08=03` together at
  1.268 s (EL71), 1.105 s (S75), 1.106 s (S68). Nothing more to 0x08 or 0x0B in the 60 s. The
  EL71 run again with `--gsm off` (no network) wrote the same values at the same times: the
  stock turns the rails on at start whether or not it finds a network. The SIM's supply is
  SUPPLY_ENABLE_1 bit 4 (`VAUDREGA_EN` in the bsp's old names), 0x0D → 0x1D at the card's activation
  and back at its deactivation, with SUPPLY_MODE bit 1 ([sim.md](sim.md) facts 1–4).
- Values marked in the Source column come from earlier traces in
  [dsp-audio-el71.md](dsp-audio-el71.md) and [dsp-audio-s75.md](dsp-audio-s75.md) (their "How the
  traces were made").

## Facts

| Reg | Name | S75 | EL71 | S68 | When; source |
|---|---|---|---|---|---|
| 0x03 | IRQ_MASK_1 | 0A | 0A | 0A | boot; S-S75, S-EL71 |
| 0x04 | IRQ_MASK_2 | 40 | 40 | 40 | boot |
| 0x06 | SUPPLY_ENABLE_1 | 0D, 1D | 0D, 1D | 0D, 1D | boot 0D, then 1D at the SIM's activation (bit 4 is the card's supply, [sim.md](sim.md)), 0D at its deactivation and at switch-off |
| 0x07 | SUPPLY_ENABLE_2 | 09, 0B | 09, 0B | 09, 0B | boot and [USB](usb.md) |
| 0x08 | RF_ENABLE | 00, 01, 03 | 01, 03 | 00, 01, 03 | boot: S75, S68 00; the radio's start 01 (VRF1) then 03 (VRF1, VRF2), with or without a network (S-RF) |
| 0x09 | — | FF | — | FF | boot |
| 0x0A | SUPPLY_MODE | 06 | 06 | 06 | boot |
| 0x0B | RF_VOLTAGE | 12, 1A | 12, 1A | 12, 1A | boot 12; the radio's start 12, then 1A between the two RF_ENABLE writes (S-RF; [gsm-l1-rf.md](gsm-l1-rf.md) fact 3) |
| 0x0C | LIGHT_ENABLE | 05, 07 | 05, 07 | 05, 07 | backlight on: 07 then 05, at every wake |
| 0x0D | — | 00 | — | 00 | boot |
| 0x0E | POWER | 10 | 14 | 10, 14 | S75 at boot, never at switch-off ([pmic.md](pmic.md) fact 14); EL71 at switch-off |
| 0x10 | CHARGE_CONTROL | 00, 08 | 00, 08 | 00, 08 | boot ([charging.md](charging.md) facts 1-3) |
| 0x12 | LIGHT_PWM1 | 00-28, 40 | 00-40 | 00-28, 40 | backlight: 40 at boot; S75 on at 28 and fades 28 to 00 one value at a time; EL71 fades through every value |
| 0x13 | LIGHT_PWM2 | 00-28, 40 | 00-40 | 00-28, 40 | as 0x12 |
| 0x14 | LIGHT_CONTROL | 3A, 3E | 3A, 3E | 3A, 3E | 3E light on, 3A off; EL71 also 3A at switch-off |
| 0x40 | AMPLIFIER_GAIN_0 | 1C, 24, 39 | 1C, 24, 39 | 16, 1C, 1E, 24, 39 | boot (24 and 1C about 9.9 s after start); S75 39 also at playback stop |
| 0x41 | AMPLIFIER_GAIN_1 | 39 | 39 | 39 | boot; S75 also at playback stop |
| 0x42 | MONO_CONTROL | 00, 01, 04, 08, 09 | 00, 02, 04, 08, 0A | 00, 02, 04, 08, 0A | playback start S75 01, EL71 02; stop 00; 04 at boot; EL71 08 and 0A key clicks (S75 08 and 09 from its code, [pmic.md](pmic.md) fact 44, not traced); 08 switch-off |
| 0x43 | STEREO_CONTROL | 00 | 00, 01, 22 | 00, 22 | boot, playback stop; EL71 22 headset mono, 01 headset stereo ([dsp-audio-el71.md](dsp-audio-el71.md) facts 35, 49) |
| 0x44 | AMPLIFIER_GAIN_2 | 24, 62, 79 | 24, 62, 79 | 24, 62, 79 | 79 boot; EL71 62 key click (S75 from its code, [pmic.md](pmic.md) fact 44); 24 switch-off |
| 0x45 | AMPLIFIER_GAIN_3 | 39 | 39 | 39 | boot |
| 0x46 | — | 00, 5F, 67 | 5F, 67 | 00, 5F, 67 | S75 00 boot; EL71 67 first key click (S75 from its code, [pmic.md](pmic.md) fact 44); 5F switch-off |
| 0x47 | VIBRA | 00-54 | 00-54 | 00-54 | [Normal drive range from stock code](vibra.md), only zero observed at boot on S75 and S68 |
| 0x48, 0x49, 0x4A, 0x4B, 0x4C, 0x4D, 0x4E, 0x56, 0x57 | PP_AMPLIFIER_1, SWITCH_MUX_1, PP_ROUTE_1, ADC_CONTROL, PP_AMPLIFIER_2, SWITCH_MUX_2, PP_ROUTE_2, MUX_INPUT, SWITCH_MUX_3 | 00 | 00 | 00 | boot, playback stop |
| 0x4F | SWITCH_MUX_4 | 00, 03 | 00, 03 | 00, 03 | 03 playback start, 00 stop |
| 0x50 | AMPLIFIER_GAIN_4_5 | 39, B9, 87-A3/2 | 39, B9, 82-87, 88-98/2 | 39, B9, 84-A0/2 | 39 boot; B9 mute and stop; loudspeaker steps below |
| 0x51 | AMPLIFIER_GAIN_6 | 39 | 39 | 39 | boot |
| 0x52 | DAC_CONTROL | 00, 70, 72 | 00, 70, 72 | 00, 72 | 72 playback start, 00 stop; S75 70 then 72 at 44.1 kHz and for stereo ([dsp-audio-s75.md](dsp-audio-s75.md) facts 10, 16); EL71 70 for headset stereo ([dsp-audio-el71.md](dsp-audio-el71.md) fact 49) |
| 0x53 | AMPLIFIER_GAIN_7_8 | 39, B9 | 39, B9, 91-AD/2 | 39, 9E, 9F, B9 | 39 boot, B9 stop; EL71 headset steps 2-16 ([dsp-audio-el71.md](dsp-audio-el71.md) fact 39) |
| 0x54 | AMPLIFIER_GAIN_9 | 39 | 39 | 39 | boot |
| 0x55 | SWITCH_MUX_5 | 00 | 00, 0C | 00, 03, 0C | boot, stop; EL71 0C headset (fact 35) |
| 0x58 | — | 02 | 02, 06 | 02, 06 | boot |
| 0x59 | SAMPLE_RATE | 00, 60, 70, 80 | 60, 70, 80 | 00, 60, 70, 80 | 70 for 44.1 kHz, 60 for the 32 kHz family (the switch-on and switch-off tunes), 80 for 48 kHz ([dsp-audio-el71.md](dsp-audio-el71.md) fact 12, [dsp-audio-s75.md](dsp-audio-s75.md) fact 16); S75 00 at boot |
| 0x5A | STEREO_MODE | 03 | 03 | 03 | boot, playback start; EL71 also at stop |
| 0x5B | I2S_RX_CONTROL | 00, 72 | 72 | 00, 72 | 72 playback start; S75 00 at boot |
| 0x5C | I2S_TX_CONTROL | 00, 72 | — | 00 | S75 only: 00 boot, 72 playback start |

**Loudspeaker volume steps** (AMPLIFIER_GAIN_4_5, step 1 to 16, from the volume-up sweeps):

| Phone | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 | 10 | 11 | 12 | 13 | 14 | 15 | 16 |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| S75 | B9 | A3 | A1 | 9F | 9D | 9B | 99 | 97 | 95 | 93 | 91 | 8F | 8D | 8B | 89 | 87 |
| EL71 | B9 | 98 | 96 | 94 | 92 | 90 | 8E | 8C | 8A | 88 | 87 | 86 | 85 | 84 | 83 | 82 |
| S68 | B9 | A0 | 9E | 9C | 9A | 98 | 96 | 94 | 92 | 90 | 8E | 8C | 8A | 88 | 86 | 84 |

- The stock player starts at step 12 on the S75 (8F) and step 10 on the EL71 (88); presses past
  either end write nothing. The S75 writes only 0x50 per step; the EL71 writes the key click
  (42 = 0A, 44 = 62) first. The S75 codes run from 0x23 down to 0x07 in steps of 2 below mute,
  the values the S75 script gives (audio-scripts.md fact 50). The EL71 codes are fact 38's.
- **Playback start:** S75 `5B=72 5C=72 5A=03 59=70 52=72 52=72 4F=03 42=01`, 0x50 about 0.2 s
  later; EL71 `5B=72 5A=03 59=70 52=72 4F=03 42=02 50=<gain>` together.
- **Playback stop:** S75 `50=B9 53=B9 40=39 41=39 42=00 43=00 4B=00 52=00` then 48, 4C, 4A, 4E,
  56, 49, 4D, 57, 4F, 55, 4D = 00; EL71 the same without 40 and 41 and with 5A = 03 after 52.
- **S68:** the player starts at step 7 (96); the switch-on and switch-off tunes write 92, short
  system tones 96 with 40 = 16. Ringtones > Volume levels 0-5 write B9, A0, 9A, 92, 8A, 84. Each
  press writes the key click first, as on the EL71. Playback start is the EL71's sequence with 59 =
  60; stop is the EL71's. Switch-off: 06 = 0D, the tune, then 0E = 14 and 0.6 s later 44 = 24, 46 =
  5F, 42 = 08. 0x58 toggles 02/06 at the stock's Bluetooth start, about 2.2 s into boot
  ([bluetooth.md](bluetooth.md)). The E71v45 does the same at 2.41 s ([board-e71.md](board-e71.md)
  fact 8).
- **Switch-off:** S75 06 = 0D, the tune, then (about 30 s later) 44 = 24, 46 = 5F, 42 = 08, no
  POWER write; EL71 06 = 0D, the tune, 14 = 3A, 0E = 14, then 44, 46, 42 as on the S75
  ([pmic.md](pmic.md) facts 13-14).

- **C81:** its start and idle writes are the S75's ([board-c81.md](board-c81.md) fact 11), and its
  audio script gives the S75's values (fact 31), so FW89's RAM-boot list for it is the S75's.

Confidence: verified (emulated), traces S-S75 and S-EL71 (2026-12-06), S-S68 and S-RF (2026-12-10),
every value seen written.

## S66 diagnostic light subset

[Stock trace setup](sgold-s66-peripherals.md). GPIO28/29 use 1011.
I²C v1 CLC = 100 at A1131B6C, BUSCON = A0007E11, SYSCON master
= 00080000. A09708xx services DATA_SRC. RTB carries the wire address
62 (7-bit 31), register then payload in ascending byte lanes. PMIC
register 00 reads FC (Dialog model 4 revision F) at guest 155 ms.
Stock at 154 ms writes 0C=06 (LED2, LED3), 12=00, 13=00, 14=00.
At 767 ms it writes 14=20 (master enable), at 1066 ms both PWM
registers 12 and 13 receive 40 and at 1787 ms both receive 50.
In the same trace, SUPPLY_ENABLE_2 (07) starts at 09 at 0.153922936 s.
At 1.066223971 s it becomes 0D. The only changed bit is VBOOST_EN
(bit 2 per BSP D1094XX.cfg). The two PWM writes at 1.066323650 and
1.066421608 s follow it. I2C_RTB (F4800018) shows 0762, 0D,
1262, 40, 1362, 40 in this order. Ghidra confirms the ARM register
stores at A15472C0 for address and register and A0970760 for data.
No separate GPIO transition accompanies the PWM writes. The panel
reset on GPIO52 at 0.756458939 s precedes the master enable.
The BSP pmic-d1094xx unit checks readback of PWM1. Log the observed
supply and PWM levels after setup. An acknowledged I²C write alone
does not establish illumination. No supply, charging or shutdown
writes in this light diagnostic.

The [additional R65 traces](sgold-r65-peripherals.md) verify this
same restricted ID and display light sequence on S65, CX65, CX70,
C75 and ME75. The shared diagnostic sends only 0C=06, 12=00 or 40,
and 14=00 or 20 following a positive FC identification.

### SGOLD Sirius emulator diagnostics

CX75 v25 / alternate M75 I2C_BUSCON=A0007E11 at A0A95FDC / A0A917A4,
I2C_RTB A0ACCCBC / A0AC85D0. D1094xx at 31 reads ID 94. Both stock
traces write 0C=06, 12=00, 13=00, 14=00 then 14=38. Use 12=40 for
CX75 and 12=20 for M75 (observed at 2.562617498 s during the ramp).
Keep the second channel at zero. No other writes for this diagnostic.

### SK65 and SK65 RU stock v50

Both profiles use I2C_BUSCON=A0007E11 (A097B894), RTB writes A09E03F8
and ID FC at 31. Stock writes 0C=06, 12/13/14=00 then 14=20 and 12=40.
Use the same diagnostic light write subset as S66.

### SGOLD user-requested switch-off

A disposable copy of the Cingular S66 in sgold-stock.md
ran with `--device siemens-s66 --sim none --trace-io I2C,PMIC --trace-time`.
After “Please insert your SmartChip”, the emulated red End key
(`emu.py key NAME f4:7200`) triggered stock shutdown. Stock wrote 0E=10 at
154 ms during boot and its last PMIC write was 0E=14 (POWER, POWEROFF set)
at 93.241362 s. The latter was a single three-byte transaction.

The polling transfer uses I2C_BUSCON A0007E11 at A1131B74, transmit master at
A1131B84, I2C_RTB 00140E62 at A1131CB0, CI=3 at A1131CC0 and SETBUM at
A1131CCC. At A1131CD0 the SYSCON response has IRQD and count 3. A1131D0C
clears BUM and A1131D10 sees IRQE. A1131D30 and A1131D3C clear IRQD and
IRQE. A1131A9C and A1131AA4 release BUSCON and disable CLC.

The code path, from Ghidra S66 s66.bin: `PASIC_PowerOff` A10090B8 sets bit 2 of the POWER
shadow and passes the whole byte to `pasic_write_reg` A10BEB70 for register 0E. When
`i2c_is_polled` A1131C30 finds the I²C driver in its polled state, `pasic_write_reg` calls
`i2c_write_polled` A1131C48 (from A10BEBAC) instead of queueing through `i2c_post`. That
function is the transfer above. It loads RTB with value, register and device in one word
and selects CI=3. After IRQD it reads the count. It requests CLRBUM and waits for BB to
clear or IRQE only while BB is set, as in A09708AC–A09708F0 ("S66 STOP
when the bus is already idle"). The three-byte write clears IRQD before IRQE
(A1131D30, then A1131D3C) and releases the controller.
Only one other site calls it (A1131FCC).

Traces with End held 7.2 s at the idle screen (`--sim virtual`, `--trace-io PMIC`): the S66 (kit
dump ef21751c, emulator 94f78e70) wrote its switch-off tune's audio registers, 07=0D, then 0E=14
alone at 418.866 s, and the emulator stopped at that write. The S65 (S65v58, emulator 2f6ddc8e,
whose D1094 model switches off on POWEROFF) lit the display at its user level (07=0D, 12=13=28) at
the key, played the same tune and wrote 0E=14 alone at 690.320 s, 6.4 s later, then stopped. Neither
stock turns the light off or touches the watchdog's POWER bits first: 0E=10 at boot and 0E=14 both
select WDT_TIME 3 s.

The same on the other SGOLD stocks, emulator 2f6ddc8e, `--sim virtual`, End pressed once to
leave the screensaver and then held 10 s: CX70v56 (0E=14 at 560.803 s), CF75v23 (547.008),
CX65v50 (249.966), SL65v53 (250.271), C72v22 (255.823), C75v24 (251.310), C65v56 (302.171),
CX75v25 (251.895) and the alternate M75 dump of [backlight.md](backlight.md) (251.977). In
each 0E=14 is the last PMIC write and the emulator stops at it. Before it come the
switch-off tune and 07=0D (on the CX75 and M75, 06=2F); none turns the light off first.
`tools/re/stock_poweroff.py` repeats this run per dump.

**The other five by their code.** Not traced, but for the C6V: M65 (the clean dump stays in the
bootcore), SP65 (it ends by itself on the S65's device), SK65 and ME75 (End has no effect). `PASIC_PowerOff` is the same 17 instructions in every SGOLD stock, and
so are the 66 of the polled write it ends in, but for call offsets and literals
(`tools/re/stock_poweroff.py --code --check`, one hash for all). So every phone's request is POWER's
shadow | 4 in that one transfer:

| Phone, firmware | `PASIC_PowerOff` | polled write | 0E at the stock's start | Proof |
|---|---|---|---|---|
| M65v58 | A123800C | A123D898 | not seen: the clean dump stays in the bootcore | code |
| SK65v50 | A09760DC | A097B968 | 10 at 0.187 s | code |
| SP65 | A1253454 | A1258CE0 | 10 at 0.157 s (the S65's emulator device) | code |
| C6V | A131A974 | A131EF50 | 10 at 0.154 s (the C65's device) | code; End held in the emulator: 0E=14 last |
| ME75v22 | A07E1054 | A07E68EC | 10 at 0.155 s | code |

10 is also the register's reset value ([watchdog.md](watchdog.md) fact 11). FW89 sends 0E=14 on all 16
phones; one whose PMIC didn't take it goes off by the watchdog 3 s after the last toggle, and the
console says "power: PMIC switch-off request failed" if the transfer itself failed.

FW89 sends this command only from `power_off()` (a requested switch-off, or the PMIC's
overtemperature on a board that charges) on a board with `power_off`, after reading a type 0 D1094
ID (FC or 94). Elsewhere it stops serving the PMIC watchdog, which switches off within 3 s. The ID
is read through `s66_transfer()` and the write ends with `s66_stop()`, as `i2c_write_polled` does:
the generic `read_bytes()` fails on a physical S66 (see the [emulator
gap](../emu-gaps/2026-12-13-s66-i2c-generic-read.md)), and so does an unconditional wait for IRQE on
an idle bus. A failure logs the phase and SYSCON. This does not qualify restart, charging, battery
measurement, other supplies or any other model's shutdown sequence.

### S66 stock mono output

The stock S66 control and the generated IMA tone in
[sgold-s66-dsp.md](sgold-s66-dsp.md) used the D1094xx ID FC, I²C
address 31. A second capture of startup audio with I2C and PMIC tracing
confirms A15472C0 writes the register and device byte to F4800018 and
A0970760 the value. Example at 5.809224–5.809294, 5062 then 83.
For mono 16 kHz playback at 46.230–46.231 the order was
5B=72, 5C=72, 5A=03, 59=30, 52=72, 4F=03, 42=02, 50=83.
On stopping at 57.608–57.611, the relevant writes were 50=B9 (mute),
42=00, 52=00 and 4F=00, in that order. Only these audio pairs on the
S66 with ID FC are in the test scope. The observed supply, stereo,
microphone, charger and vibrator controls are outside this test.

### S66 RAM light read and stop handshake

On the stock S66 Cingular control, I2C v1 at F4800000, trace time
0.155060–0.155155 s, A15472C0 loads RTB with 0062, A15472D8 selects
two bytes and A15472F8 starts master activity. A0970954 sees SYSCON
04980230 (IRQD, count 2). A09709A4 selects one byte, A09709BC sets
repeated start and A09709D8 loads 63. A0970514 sees 00980130 (IRQD,
count 1). A0970608 clears TRX. A097062C and A0970640 set STP and
ACKDIS. A0970664 selects one byte, then A0970668 reads RTB to advance
the receive phase. The PMIC supplies FC. A0970514 sees 000801A0
(IRQD and IRQE, count 1). A0970594 sets INT, A0970598 reads RTB and
A09705AC clears INT. A0970904 and A0970918 clear IRQE and IRQD.

At 0.767373–0.767446 s the stock 14=20 transfer uses RTB 1462 and
CI=2, count 2 at A0970690, CI=1 at A0970754, payload 20 at A0970760
and count 1 at A0970690. A09708D0 releases BUM, A09708D8 sees IRQE,
then A0970904 and A0970918 clear IRQE and IRQD. This establishes the
bus protocol only.

### S66 STOP when the bus is already idle

On a physical S66 a read can reach the STOP wait with SYSCON 02080028 after consuming the byte (seen
after registers 07 and 00). This is master mode with STP, IRQD and LRB set, CO zero, bus busy (BB)
and master busy (BUM) clear, and no IRQE. LRB on a terminal read can reflect the master's own NACK.
Transmit and address ACK checks still apply.

Read-only Ghidra inspection of the Cingular S66 ARM handler confirms that
A09708AC–A09708BC tests BB (bit 4). If clear, it goes straight to A09708F4.
Otherwise it requests CLRBUM at A09708D0 and checks BB at A09708D8–A09708E0
and IRQE (bit 7) at A09708E4–A09708F0. The loop ends when BB clears or
IRQE sets. The common tail clears IRQE then IRQD at A0970904 and A0970918.
So an unconditional IRQE wait fails on an idle bus.
The stock emulator ID read at 0.155155829 s had both idle and IRQE, so
the emulator alone does not exercise the physical idle-only completion.

The diagnostic checks for protocol errors and bounds the wait to 3 ms.
An idle-only completion also requires BUM clear and master mode. Readback
of 07 is logged separately before the remaining PWM and control reads.
Supply settings remain untouched. A successful transfer does not prove
that the physical backlight is on.

### S66 light sequence and pulse

A physical S66 identifies as FC and reads back 07=09, 12=40, 13=40 and 14=20 with the pattern
visible under external light only: without VBOOST_EN (07=0D) the display stays dark. With the stock
enable sequence above it lights and is restored (`active=1 restored=1`). Every SGOLD board and build
uses this boost path, as each stock does ([backlight.md](backlight.md) fact 3).

In the Cingular stock shutdown trace the idle fade ends with 12=00, 13=00, 07=09 at 79.121477551,
79.121574470 and 79.121671361 s. The
pulse below ends in this order, also at once when a readback fails.

The RAM images set the light only after verifying dark PWM levels, master state, FC and the exact
initial supply value, and check the restored register values afterwards. Their input thread turns
the light off after 15 seconds idle; a key still reaches its consumer and wakes the light. Failed
transfers disable automatic attempts for the rest of that boot. `FW89_S66_PULSE=1 python3
test/emu/sgold_nsh.py --board s66 --name s66-pulse` builds a single three-second pulse for diagnosis
(build/s66-ram-pulse).
