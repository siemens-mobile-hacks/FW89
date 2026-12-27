# Accessory detection on the system connector

How the EL71 and S75 show what is plugged into the system connector, and how FW89 tells a headset
from it.

## Summary

Neither phone has a headset-detect pin (board-el71.md fact 47). What is plugged into the system
connector shows on four lines next to the serial console: AC_RX (USART0 RXD), AC_CTS
(USART0 RTS), AC_RTS (USART0 CTS) and AC_DCD (DSPOUT0). Some accessories tie a line to AC_TX
(USART0 TXD), so its level follows what the phone drives there. With AC_TX idle high, as it is
between console characters, a stereo or mono headset can be told from the data cable and from
"nothing plugged" by the levels alone.

audiod uses this for routing (speaker or headset) and to pause when the headset is unplugged.
The line codes are the bsp's board model, which is all the emulator knows, and the stock's own
table (facts 8, 11); they have not been checked on real phones.

## Facts

Trace T-EL71-ACC ([dsp-boot.md](dsp-boot.md#how-the-traces-were-made)).

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | **Lines:** EL71 AC_RX = GPIO 11, AC_TX = 12, AC_CTS = 13, AC_RTS = 14, AC_DCD = 15 (the trace's pin names). The bsp maps USART0_RXD → AC_RX, USART0_TXD → AC_TX, USART0_RTS → AC_CTS, USART0_CTS → AC_RTS, DSPOUT0 → AC_DCD on both phones; FW89's generated `board.h` names them `FW89_GPIO_AC_*`. | el71, s75 | T-EL71-ACC (pin names); bsp `lib/data/board/include/siemens-sg2-elka.toml` and `siemens-sg2-x75.toml` `[gpio.aliases]` | verified (emulated) |
| 2 | **EL71 line codes** (AC_RX, AC_CTS, AC_RTS, AC_DCD; "TX" = follows AC_TX): none 0 0 1 1; data cable 1 0 0 0; USB cable TX 0 0 0; boot box 1 0 1 1; TTY 0 0 0 TX; music cable TX TX 0 TX; mono headset TX TX 0 1; **stereo headset 0 TX 0 1**; ATC device 1 1 1 0. | el71 | bsp `siemens-sg2-elka.toml` `[peripheral.IO_CONNECTOR]` | from emulator model |
| 3 | **S75 line codes:** none 0 1 1 1; data cable 1 0 0 0; USB cable 0 0 0 0; boot box 1 1 1 1; desktop charger 0 1 0 TX; TTY 0 TX 1 0; TTY (x55) TX 1 0 0; music set 0 1 1 0; mono headset TX 0 TX 0; **stereo headset TX 1 0 TX**; ATC device 1 1 1 0; A2I device 0 1 0 1. | s75 | bsp `siemens-sg2-x75.toml` `[peripheral.IO_CONNECTOR]` | from emulator model |
| 4 | **With AC_TX high**, the codes that route audio to the headset are unique: EL71 mono and stereo headset and music cable all read CTS 1, RTS 0, DCD 1 (no other EL71 code does); S75 stereo headset reads RX 1, CTS 1, RTS 0, DCD 1 (the desktop charger differs in RX, TTY x55 in DCD) and mono headset RX 1, CTS 0, RTS 1, DCD 0 (unique). | el71, s75 | facts 2–3 | inference |
| 5 | **Stock probe after a connector change:** the EL71 switches AC_RX, AC_TX, AC_CTS, AC_RTS and AC_DCD to GPIO inputs (0x00008100, PCs A04D1B5C), then for each line in turn reads it and writes it back (PCs A04D186C/A04D1878/A04D1884): AC_TX becomes an output driven high (0x00008700), AC_RX goes to ALT3 and AC_CTS, AC_RTS, AC_DCD to ALT2 (inputs), and it reads all four levels several times (PC A04D1BB0). At boot it does the same with the data cable in (0.840 s); at 19.98 s, when the connector changed, it read RX 0, CTS 0, RTS 1, DCD 1 ("none"). | el71 | T-EL71-ACC 0.840452–0.840655 s, 19.980020–19.981752 s | verified (emulated) |
| 6 | The trace of fact 5 ends 2 ms after its reads (an emulator sleep stall, [fixed since](../emu-gaps/README.md#fixed-upstream)), so the stock reaction to the headset itself was not traced at idle. During playback the stock player does see the hot plug and restarts on the headset (dsp-audio-el71.md facts 34, 48). | el71 | T-EL71-ACC (no access after 19.981752 s); T-EL71-ST-HS | verified (emulated) |

## Sequence (FW89)

FW89 (`platform/accessory`) sets AC_CTS, AC_RTS and AC_DCD up as inputs at init and leaves AC_RX and
AC_TX to the console UART. The S75 has its own table of codes; the E71 and S68 use the EL71's. It
reads AC_RX, AC_CTS, AC_RTS, AC_DCD and the level AC_TX reads back, and matches the four lines
against the board's whole table of codes (facts 2-3), with "TX" standing for the TX level just read.
A unique match names the accessory. Several matches of different kinds (which can happen when TX
reads low, fact 7) give "other"; so does no match. A reading taken while a character goes out can be
wrong, so audiod only acts on two equal readings in a row.

While a headset is in and is being followed, `accessory_headset()` reads only the headset's own lines
(facts 9, 10): its unplug line and its button's, and never the whole code. A headset that was last looked at more
than a second ago is matched against the table again, since another accessory may be in its place.

**The pins.** AC_RTS, and on the S75 AC_CTS, interrupt when something pulls them low: with nothing
plugged in they are high, and every headset holds one of them low. 200 ms later the lines are matched as
above, 10 ms apart; two readings of a headset take AC_RX and AC_TX from the UART in the stock's order
(fact 14), and its unplug line's rising edge gives them back. An edge that a deep sleep hides is found
when the phone next wants to sleep and at the next question. A data cable, a charger or any other
accessory changes nothing. While a headset is in, AC_TX is low, so nothing but the headset's own lines
is asked: the lines of the S75's mono headset would read as a USB cable. Differences from the stock:
AC_TX isn't driven for the detection itself, only for `accessory_headset_type()`; the button is polled
by audiod and has no interrupt; and the console and OBEX have no line while a headset is in, as in the
stock. `fw89 audio keep-uart` (debug images) leaves the console its lines until the next start; the
emulator tests that type with a headset in need it.

The same lines answer two more questions: `accessory_uart_peer()` (a data cable, USB cable, boot box or
an unknown accessory that holds AC_RX high as an idle transmitter does, any of which keeps the phone
awake, [../sleep.md](../sleep.md)) and `accessory_usb_sample()` (whether
this can be a USB cable). A character arriving pulls AC_RX low: the EL71's data cable then has no code and a
boot box reads as nothing plugged in. So a UART peer is gone only after 100 ms without its code, and an
OBEX session's cable only after two such readings without a character in between.
`accessory_usb_confirm()` then drives AC_TX low for 10 ms to tell a USB
cable from a serial one (fact 12); the S75 needs no such question.

`accessory_headset_type()` tells the stereo headset, the mono one and the music cable apart, whose
audio routes differ (fact 13). On the S75 the code does. On the others the mono headset reads as the
music cable while AC_TX is high and as the stereo headset while it is low, so the first time such a
reading comes FW89 holds AC_TX high (if it was low) and then low, 10 ms each: AC_RX tells the stereo
headset, AC_DCD the music cable. The answer holds until the headset is gone or the lines rule it
out. This and
`accessory_usb_confirm()` are the only times FW89 takes AC_TX from the console.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 7 | **With AC_TX low the S75's headsets can't be told apart from other accessories:** the stereo headset (0 1 0 0) reads like the desktop charger and the mono headset (0 0 0 0) like the USB cable. The EL71's stereo and mono headsets both read 0 0 0 1, which no other EL71 code does, but its music cable (0 0 0 0) reads like its USB cable and TTY. Older emulator versions read AC_TX low while USART0 owned it ([fixed](../emu-gaps/README.md#fixed-upstream)); the EL71's hot plug was tested on such a version. | el71, s75 | facts 2–3; `test/emu/audiod_test.py` (EL71 hot plug moves audiod to the headset and back) | verified (emulated, EL71); the S75's detection in FW89 is not recorded as tested |
| 8 | **The EL71 stock's code** is one byte: the low nibble read with AC_TX high, the high one with it low. Bit 0 = AC_RTS low, bit 1 = AC_CTS high, bit 2 = AC_DCD low, bit 3 = AC_RX high. `acc_detection_code_to_type` (A06F0F34) turns it into a type: 4 = mono headset for **0x1B and 0x5F**, 5 = stereo headset for **0x13 and 0x57**, 0x17 = serial data cable for **0x44, 0xCC and 0xDD**, 7 and 8 = boot box for 0x88 and **0x99**, 9 or 10 = USB cable for 0x5D. Each headset's two codes differ only in AC_DCD. The E71's stock has the same routine (A06E4C4C has its comparisons). | el71 (e71: located only) | A06F1094 (nibble), A06F10F8 (both halves), A06F0F34 | read in the code |
| 9 | **EL71 headset while it is in** (`acc_phy_headset_lines_register`, A0785F44): AC_RTS's rising edge means unplugged. Both edges of AC_DCD are the button: low is pressed (`acc_line_is_active`, A04CDFD8, takes DCD low as active). `acc_phy_headset_hisr` (A0785BEC) reads the button again after 50 ms (50000 us, constant at A07862A0) and reports it only when it changed. The whole code is not read again until the headset is gone. Both lines are interrupts the whole time, nothing polls them: AC_RTS (GPIO 14) is CAPCOM1 CC2 and AC_DCD (GPIO 15) CAPCOM1 CC6; neither has an external interrupt input. SCCU_HWWAKEUP has a bit that lets a CAPCOM pin end the deep sleep (EXT_EN, by the register's description); the EL71's stock leaves it clear, the S75's sets it ([clocks.md](clocks.md) fact 34). Whether the stock sleeps deeply with a headset in, and whether the button then wakes it, isn't known. | el71 | as given | read in the code |
| 10 | **S75 headsets the same way,** with lines by type (A03769B8-A03769D4, registered at A03767F4): the stereo headset is unplugged when AC_RTS rises and has its button on AC_CTS; the mono headset is unplugged when AC_CTS rises and has its button on AC_DCD. Low is pressed (A03766A4), after 50 ms (constant at A0376B2C). | s75 | S75v47, as given | read in the code |
| 11 | **The S75 stock's code** (A032C460; bits in [usb.md](usb.md), "Cable recognition") has two codes for each headset too: mono **0x7B and 0x59** (they differ in AC_DCD), stereo **0x6C and 0x7D** (AC_CTS). Serial cables are 0xFF, 0xBB and 0x33, and 0x99 is its type 6. 0xBB and 0x99 read as the two mono headset codes while AC_TX is high, so FW89, which doesn't drive AC_TX, can't have them. | s75 | S75v47, as given | read in the code |
| 12 | **USB or serial cable on the EL71:** with AC_TX high both read 1 0 0 0. The stock drives AC_TX low (state 6 of `acc_detection_process`, A06F10F8), waits 10 ms (0x2710 µs), reads again (state 8) and drives it high. RX low then makes the code 0x5D, a USB cable, RX still high 0xDD, a serial one. 0x5D counts as USB only while the PMIC reports USB power (type 9, else type 10); 0xDD, 0xCC and 0x44 are serial cables with or without power. | el71 | A06F0F34, A06F10F8 | read in the code |
| 13 | **Which route a headset gets:** `audio_routing_set_source_code` (A0512C00) turns the accessory's device id into the script's WiredAcc: 0x14, the mono headset, is HsetMono (7), 0x15, the stereo one, HsetSt (8), and 0x20, the music cable, 19, past the last name of the selector (MobSound, 18). | el71 | A0512C00 | read in the code |
| 14 | **A headset gets AC_TX and AC_RX away from the UART.** 210 ms after the plug and one reading with AC_TX high and one with it low, the stock releases AC_DCD, AC_RTS, AC_CTS and AC_RX (0x8100 each), then AC_TX (0x0100: an input, driven by nobody), 5 ms later it takes the unplug line and the button's line as CAPCOM inputs (0x0003) with their interrupts (facts 9, 10). It stays so until the headset is gone. The SGOLD stocks keep AC_TX high instead ([sgold-accessory.md](sgold-accessory.md) fact 6). | el71, e71, s75, s68 | recorded stocks, `--trace-io GPIO,CAPCOM0,CAPCOM1`, stereo and mono headset: EL71v45, E71v45, S75v40, S75v52, S68v52 | verified (emulated) |
| 15 | **The interrupts:** EL71, E71 and S68, both headsets: AC_RTS rising (CAPCOM1 CC2, CCM0 = 0x0100), AC_DCD both edges (CAPCOM1 CC6, CCM1 = 0x0300). S75 stereo: AC_RTS rising, AC_CTS both edges (CAPCOM0 CC6, CCM1 = 0x0300); S75 mono: AC_CTS rising (CAPCOM0 CC6), AC_DCD both edges. | el71, e71, s75, s68 | as fact 14 | verified (emulated) |
| 16 | **Why it matters:** with the S75's two headsets and the EL71's mono headset and music cable AC_RX follows AC_TX (facts 2, 3). A UART that keeps both pins receives what it sends. | el71, s75 | facts 2, 3 | inference |

### S75 Mobile Music Set (IMS-700)

The S75 connector model (fact 3, hwdb `board/include/mixins/siemens-accessory-lumberg.toml`,
`music-set`) connects the set's A and B to PMIC STEREO1_OUT and STEREO2_OUT. The TTY has the
same code 0110 with TX high, but CTS follows TX on the TTY and stays high on the set. FW89
checks CTS with TX low for 10 ms on this code. DCD returns high on unplug. Neither of the
headset unplug lines falls, so detection is by polling. There is no button or microphone.
The set uses the volume-controlled stereo output like a music cable. This is the emulator
wiring, unverified on hardware.

## Open questions

1. The codes are the emulator's board model and the stock's table. Whether real accessories pull the lines this way,
   and whether the stock firmware also talks to them over the serial lines (Siemens accessories
   identify themselves on the connector), is unknown.
2. The music cable reads as the mono headset while AC_TX is high (fact 2); FW89 then takes its AC_DCD,
   which follows AC_TX, for a button. It is high whenever the console is quiet.
3. The stock firmware drives AC_TX itself for every accessory; FW89 relies on the UART's idle level
   but for facts 12 and 13.
4. Whether a real phone's console did hear itself with a headset in (fact 16) was not seen: the
   emulator's connector passes levels, not characters. Whether AC_TX floats or is pulled while released
   isn't known.
5. Whether the CAPCOM registers keep their setting over a deep sleep on a phone. If not, an unplug is
   noticed at the next sleep instead of at once.

## To test on a phone

With the debug image: plug a headset in and out while the phone is idle, then the data cable: the console
must answer, and the log must have no commands nobody typed.

1. Play music on a wired headset and press its button: the music must not move to the loudspeaker.
2. Pull the headset: playback pauses and moves to the loudspeaker.
3. `fw89 audio lines` with each accessory at hand, the headset's button up and held.
4. Play music on a mono headset: it must sound, no louder than a stereo one at the same volume, and
   `fw89 audio lines` must name it. The same with a stereo headset, on both ears.
