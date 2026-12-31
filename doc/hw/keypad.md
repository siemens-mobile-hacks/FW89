# Keypad, END key, slider

How the SGOLD2 phones' keypad controller works, the stock's key codes, and FW89's input driver. The
key positions per phone are in the board docs ([EL71](board-el71.md), [E71](board-e71.md),
[S75](board-s75.md), [S68](board-s68.md)); the SGOLD phones' are in
[sgold-board-facts.md](sgold-board-facts.md).

## Summary

The keypad controller (KEYPAD, 0xF4D00000) scans the matrix and debounces it in hardware. It raises
INT0 when a key goes down or the set of held keys changes, and INT3 when all keys are up. It doesn't
repeat keys, so repeats, long presses and the "END held since power-on" rule are FW89's software
(`platform/input/`). The scan columns are the KP_OUT pins plus KP_IN4–6 used as outputs. A key from
a KP_IN line to ground (END, and the side keys) shows in every column, and column 8, which nothing
drives, shows only those.

The stock firmware turns key positions into its own key codes through a table chosen by hardware ID
(facts 16–19). FW89 names the keys by those codes and gives them roles in `boards/<board>.toml`
`[keys]`; on the EL71 the roles of [2,6] and [2,10] are deliberately swapped (fact 19).

The EL71's slider reaches two GPIOs. Each GPIO's alternate input function is an SCU external
interrupt, and the stock firmware takes both edges and debounces them in software. The other SGOLD2
phones FW89 supports have no slider. The SL65's, an SGOLD phone, is in [sl65-slider.md](sl65-slider.md).

Code: `hal/src/keypad/keypad.c`, `hal/src/gpio/gpio.c`, `platform/input/`,
`os/nuttx/boards/pmb887x/src/pmb887x_input.c` (`/dev/keys`), `services/init/src/key_log.c`
(`fw89 key-log`). Tests: `test/hal/suites/keypad.c` and `gpio.c` (HAL suites), `test/host/platform/`
(state machine), `test/emu/key_log.py` (emulator).

Unless stated otherwise, "stock trace" means a stock boot of EL71v45 (or S75v40) traced with
`emu.py start --serial --trace-io KEYPAD,GPIO,SCU --trace-time` and the default ONLINE startup.
Times are emulated seconds, and the trace is not committed. Ghidra names are as they stand in
`/es89/EL71`.

## Facts

### Keypad controller

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | Registers: CON +0x10, PORT0–2 +0x18/+0x1C/+0x20, ISR +0x24, INT0–3_SRC +0xF0..+0xFC; VIC sources INT0 108, INT1 109, INT2 110, INT3 111. ID reads 0xF046C0xx. | el71, s75 | bsp `lib/gen/pmb8876_regs.h`; bsp `unit/keypad/test.c` | verified (emulator, HAL suite `keypad`) |
| 2 | PORTn holds four scan columns, one byte each: column c is byte c%4 of PORT(c/4), bit n of the byte is KP_INn, active low. Columns 0–3 are driven by KP_OUT0–3 (pins 7–10) in output function ALT0. Columns 5, 6, 7 are driven by KP_IN6, KP_IN5, KP_IN4 (pins 6, 5, 4) in output function ALT1. Columns 4 and 8 have no driver. | el71, s75 | bsp `unit/keypad/scan.c`; pmb887x-emu `qemu/hw/ifx/keypad/keypad.c` | verified (emulator) |
| 3 | Stock pin setup: KP_IN0–4 = 0xA001 (input ALT0, pull-up, ENAQ); KP_OUT0–3 = 0x1010 (output ALT0, open drain); KP_IN5 = 0x1020 (output ALT1, open drain: column 6); KP_IN6 = 0xA100 (GPIO input, pull-up: unused). At 0.136 s every matrix pin is first set to 0xA100. | el71, s75 | stock trace, PC A04D1884 (EL71), the same values on the S75 | verified (emulator) |
| 4 | Stock controller setup (Ghidra FUN_a0518158): CON = 0, then CON = 0x101. INT0_SRC and INT3_SRC get CLRR, then SRE. INT1_SRC and INT2_SRC are written 0 (off). The handlers are irq_handler_KEYPAD_PRESS (A0518044) on INT0 and A0517F30 on INT3, both at VIC priority 2. | el71, s75 | Ghidra /es89/EL71 FUN_a0518158; stock trace 0.9606 s, PC A05181CC..A0518278 | from stock code, verified in trace |
| 5 | CON's fields: the bsp calls bits 7:0 FIRST_REPEAT_DELAY and bits 15:8 NEXT_REPEAT_DELAY. The emulator uses the low field as the debounce ((N+1) × 10 ms) and the high one as the delay of the one-shot INT2. With 0x101, a key to ground is reported ≥ 20 ms after it goes down. | el71, s75 | bsp `pmb8876_regs.h`; pmb887x-emu `keypad.c`; HAL suite `keypad` ("after the 20 ms debounce") | verified (emulator); hardware meaning of the fields: inference |
| 6 | A key from KP_INn to ground pulls bit n low in all nine columns. Column 8 (PORT2 byte 0) shows only such keys. The stock decoder reads column 8 separately from the matrix (FUN_a04b6930). A matrix key on a row that column 8 shows low can't be told apart, so FW89 ignores matrix bits on those rows. | el71, s75 | bsp `unit/keypad/scan.c` ("manual output low reaches the keypad input"); Ghidra FUN_a04b6930, FUN_a04b7940; HAL suite `keypad` | verified (emulator) |
| 7 | Interrupts (emulator model): INT0 after the debounce when a key goes down, and again when the set of held keys changes. INT3 when the last key goes up. INT2 once per hold, after CON's high field. While keys are held the port is rescanned every 100 ms. There is no hardware autorepeat. | el71, s75 | pmb887x-emu `keypad.c`; bsp `unit/keypad/scan.c`; `test/emu/key_log.py` | verified (emulator) |
| 8 | END (KP_ON_OFF) goes to the PMIC. The PMIC's ON_OFF_OUT drives KP_IN0, so END is a key from KP_IN0 to ground. Held at start (ONLINE), the stock trace reads PORT0 = PORT1 = 0xFEFEFEFE and PORT2 = 0xFFFFFFFE. | el71, s75 | board-el71.md fact 5; bsp `siemens-sg2-elka.toml` END_KEY; stock trace | verified (emulator) |
| 9 | Stock END level read (pmic_on_off_output_read, A0518370): KP_IN0 is set to 0xA100 (GPIO input, pull-up), its DATA bit (0x200) is read, and 0xA001 is restored. power_key_is_pressed (A04B7AB0) takes a low level as END down. FW89 reads END at start the same way (`hal_keypad_end_held`). | el71, s75 | Ghidra /es89/EL71 A0518370, A04B7AB0; HAL suite `keypad` ("END level read from KP_IN0 agrees with the scan") | from stock code, verified (emulator) |
| 10 | The stock INT0 handler writes INT0_SRC = SRR (SRE off) and INT3_SRC = 0, snapshots PORT0/1/2 to RAM (A8E0A948/4C/50), and turns SRE back on later from a task (PC A0518444). FW89 instead clears the request (CLRR) and keeps SRE on: the controller only raises INT0 on a change (fact 7). The Ghidra names keypad_read_port1/0/2 (A0518334/48/5C) return PORT0, PORT1 and PORT2 respectively. | el71 | stock trace 0.9731 s, PC A0518054, A0518060, A0518150, A0518444; Ghidra | from stock code |


### GPIO and external interrupts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 11 | GPIO_PIN(n) at 0xF4300020 + 4n, one word per pin. IS 2:0 (input function ALTk = k+1), OS 6:4 (output function ALTk = (k+1)<<4), PS 8 (1 = GPIO mode), DATA 9 (level; reads the pin), DIR 10 (1 = out), PPEN 12 (open drain), PDPU 14:13 (1 pull-up, 2 pull-down), ENAQ 15. A pin in GPIO output mode with an input function selected feeds that function the level it drives. | el71, s75 | bsp `pmb8876_regs.h`; HAL suites `gpio` and `keypad` | verified (emulator) |
| 12 | SCU external interrupts: SCU_EXTI_EDGE (0xF440003C) has 2 bits per line, line n at bits 2n+1:2n (1 rising, 2 falling, 3 both). EXTI0..4_SRC are at 0xF44000B8..C8, EXTI5..7_SRC at 0xF44000F4..FC. VIC sources are 48..55. The emulator models them edge-triggered. | el71, s75 | bsp `pmb8876_regs.h`; pmb887x-emu `scu.c`; HAL suite `gpio` | verified (emulator) |
| 13 | Pin-to-line, input function ALT2: KP_IN0 → EXTI0, KP_OUT0 → EXTI1, MMCI_DAT1 (39) → EXTI1, and DIF_HD (99) → EXTI7. The stock firmware configures pin 99 as IS ALT2 and enables EXTI7 for it. | el71, s75 | `third_party/hwdb/soc/pmb887x/pmb8876.cfg` (`.gpio` lines); stock trace 1.2533 s; Ghidra FUN_a0518820 | from stock code, verified (emulator) |
| 14 | Stock slider setup, only when the firmware's hardware ID is 0x28, the EL71 (init_slider_detector, A04B826C). Pin 39 goes 0x0500 → 0x8500 → 0x0203, and pin 99 goes 0xC100 → 0xC300 → 0x0203 (input ALT2, no pull). EXTI1 and EXTI7 get CLRR and both edges (SCU_EXTI_EDGE 0x1C090 → 0x1C09C, at 1.2533 s), priority 2. Their SRE is turned on at 4.7517 s. FUN_a05186e8 attaches pin 39 to EXTI1 (IRQ 0x31) and FUN_a0518820 attaches pin 99 to EXTI7 (IRQ 0x37). On the S75, pin 39 stays 0x0500 (GPIO output low) and pin 99 stays 0xC100. | el71 (s75: none) | stock traces, PC A04D1878/A04D1884, A05486F0, A0548470, A0548498; Ghidra A04B826C, FUN_a05186e8, FUN_a0518820 | from stock code, verified in trace |
| 15 | Stock slider handling: an edge disables both lines and starts "SliderDebounceTimer" with 21 ticks (FUN_a04b8240). If a tick is a 4.615 ms TDMA frame, that is 97 ms. After it, FUN_a04b85a8 re-enables both lines, and FUN_a04b8110 derives a state from (pin 99, pin 39): (1,0) → 1, (0,1) → 2, (1,1) → 3, otherwise 0. is_slider_open(0)/(1) (A05185CC) read pin 99 and pin 39. The stock locks the keys in state 2 (pin 99 low, pin 39 high; hwdb's EL71 board note). That this is the closed position of a physical EL71 is not confirmed. The emulator's slider sensor drives pin 39 as "open" and pin 99 as "closed". | el71 | Ghidra FUN_a04b8240, FUN_a04b85a8, FUN_a04b8110, A05185CC; `test/emu/el71/goldens/key-log.txt` | from stock code; tick length: inference |

### Key codes and names

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 16 | The stock key-code table is chosen by hardware ID (FUN_a04b91e0 calls GetHWID, A05613A4). The ID is (straps & 0xF) + 0x20 (FUN_a05612ec): 0x28 on the EL71, 0x20 on the S75. For 0x28 the table is at A08089D4, with counts (17, 5, 5) at A08088C4; for 0x20 it is at A08088DC. Entries are {32-bit inverted bit mask, 8-bit code}; FUN_a04b66b8 decodes them. The S75v40 fullflash has a table in the same format at A03F2DD4. | el71, s75 | Ghidra /es89/EL71 FUN_a04b91e0, A05613A4, FUN_a05612ec, FUN_a04b66b8, data A08088C4, A08089D4, A08088DC | from stock code |
| 17 | EL71 codes (ID 0x28). Column 0, KP_IN1–4: '1' '4' '7' '*'. Column 1: '2' '5' '8' '0'. Column 2: '3' '6' '9' '#'. Column 3, KP_IN0–4: 0x3B, 0x3E, 0x1A, 0x3D, 0x3C (up, right, centre, left, down). Column 6, KP_IN0–4: 0x0B (SEND), **0x11**, **0x1D**, 0x01 (left soft), 0x04 (right soft). Column 8, KP_IN0–4: 0x0C (END), **0x14**, **0x15**, 0x0D, 0x0E. | el71 | Ghidra data A08089D4 | from stock code |
| 18 | S75 codes (ID 0x20). Column 6, KP_IN1/2: 0x11 and 0x1D, the same codes as the EL71. Column 8, KP_IN0–4: 0x0C, 0x0E, 0x0D, 0x14, 0x15. In bsp names that is END, VOLUME_DOWN, VOLUME_UP, CAMERA, PLAY_PAUSE, so 0x0D = volume up, 0x0E = volume down, 0x14 = camera, 0x15 = the S75's PLAY_PAUSE. The stock CamUI key observer (FUN_a067fd40) names 0x14 "Camera Key", 0x1D "TASK key" and 0x11 "OPERATOR_KEY". The FAK defaults (records of 0x48 bytes from A082D804) give LEFTJOKER = NAT_MEDIA_PLAYER, RIGHTJOKER = NAT_INT_BROWSER, SIDEKEY1 = NAT_CAM_TAKE_PICT, SIDEKEY2 = NAT_MEDIA_PLAYLAST, SIDEKEY3/4 = volume up/down, and DIRECTCALL = none. | s75, el71 | Ghidra data A08088DC; Ghidra FUN_a067fd40; data A082D804 | from stock code |
| 19 | **EL71 names.** [1,6] is the key the schematic labels DIRECT LINE (code 0x11, the S75's OPERATOR key, bsp `BROWSER`). [2,6] is the key labelled MUSIC (0x1D, the S75's TASK key, bsp `MUSIC`). [2,10], the side push-to-talk key, is code 0x15, the S75's PLAY_PAUSE, and bsp `PLAY_PAUSE`; the firmware has no separate push-to-talk code. [1,10] is the camera key (0x14), [3,10] volume up (0x0D), [4,10] volume down (0x0E). In the stock EL71 at idle, [1,6] (QEMU F5) opens the music library and [2,6] (F6) opens the media player and starts playback; [2,10] (F7) and [1,10] (F8) show nothing. **FW89's roles** (`boards/el71.toml`, D20): app switcher [1,6], play/pause [2,6], music [2,10]. By the stock codes the last two would be the other way round; the swap is wanted. | el71 | facts 16–18; schematic (board-el71.md fact 4); stock runs in the emulator, one boot per key | from stock code, verified (emulator) |
| 20 | **\* held at power-on.** \* is a matrix key in every board's table (EL71, E71, S75, S68 and the 16 SGOLD boards of the sgold image; boardgen `keys`), never on END's input line, so an END still held to switch on hides nothing (fact 6): column 7 on every board, row KP_IN0 on the SGOLD phones (END on KP_IN1) and KP_IN4 on the SGOLD2 phones (END on KP_IN0). Held since power-on, it shows in PORT0–2 once the controller is set up (facts 4, 7: the matrix is rescanned every 100 ms while a key is held), so 100 ms after `input_init` the ports say whether it is down. Neither the stock boot (bootcore, S66/S65/EL71/S75 stock start-up up to FW89) nor FW89 had a power-on function on \*: in the emulator each of those boots to FW89's UI with \* held from the start. The SK65's COP8 (sgold-sk65.md) reports a held key as a press, read at the same time | el71, s75, s66, s65 | `test/emu/cpu_star_test.py`; boardgen tables | verified (emulator) |
| 21 | **Stock slider positions.** After the debounce, state 1 of fact 15 (pin 99 high, pin 39 low) goes out as pseudo-key 0x18, **open**; state 2 (pin 99 low, pin 39 high) as 0x16, **closed**; state 3 (both high, between the ends) as 0x17; both low is recorded as an error and sends nothing. The light's handler takes 0x17 and 0x18 as open: display and keypad are lit, locked or not. On 0x16 the keypad's light goes out and stays blocked until the slider opens, and the display's goes out too if the keys are locked already | el71 | Ghidra /EL71 `slider_process_debounced_event` A04B84E8, `slider_get_transition` A04B8110, `keypad_report_accessory_step` A04B892C, `Kbd_UpdateLightOnKeyEvent` A08DD0D6 (pointer at A8DF3500) | from stock code |
| 22 | **What the stock's UI does.** Closing: to the idle screen, and with the slide lock set and the keys unlocked, the "locked" pop-up and the lock; with another application in front it asks "Continue?" first. Fully open (0x18) always unlocks, whatever locked the keys, and the idle screen comes 100 ms later. Half-way (0x17) leaves the lock on, lights the phone and plays the slider's sound 0x1B, the only one that these positions trigger | el71 | Ghidra /EL71 `IdleUI_HandleSliderEvent` A0671CBA, `SliderUI_HandleClose` A0671C12, `KbdUnlock` A08DD386 | from stock code |
| 23 | **The automatic key lock.** Its timer's function locks without a look at what is shown over the idle screen, notices of missed calls included. One state of the idle screen holds it off (its +0x134 is 1; in it the screen isn't drawn either; what sets it wasn't found). The timer runs on the idle screen only, isn't started in a direct call, and is started anew when the idle screen loses the front. A call that comes in unlocks, and the lock is put back after it | el71 | Ghidra /EL71 `Screensaver_AutoKeyLockTimerProc` A05C52F6, `Screensaver_RestartAutoLockTimer` A05C5348, `MainScreen_OnGuiEvent` A05C47D6, `IdleGui_OnRedraw` A06708E2, `CSM_cc_call_onMessage` A05BD6C4 | from stock code |
| 24 | **How the stock's keys unlock.** The slider switch type is 1 on the EL71 (`Kbd_GetOpenCloseSwitchType`, set in `Kbd_DetectOpenCloseSwitch`); `IsSliderClosed` gives 1 closed, 0 open, 2 half-way. Closed and locked, any key, short or held, the centre one included, shows "Keypad locked / Press [END] or open slider to release" for 4 s. END then asks "Press 'OK' to release" for 3 s, with OK on the left softkey, which unlocks and lights the display. The centre key and the right softkey close the question and leave the keypad locked; opening the slider unlocks from inside it too. Open and half-way the hint names a held `#`. A held `#` unlocks in every position, but closed the slider covers it | el71 | Ghidra /EL71 `Kbd_DetectOpenCloseSwitch` A08DCBCA, `IsSliderClosed` A08DD892, `KeyLock_ShowUnlockPopup` A066BB5C (descriptors A0853460 closed, A08534B4 else), `KeyLock_ShowUnlockHintPopup` A066BC22 (A0853508), `KeyLock_UnlockPopupOnKey` A066BB9C; stock run with each key | from stock code, verified (emulator) |
| 25 | **In the dark.** The first key on the closed, dark, locked phone shows the hint at once, without the light; the first END shows the question at once and lights the display, not the keypad | el71 | stock run | verified (emulator) |
| 26 | **The side keys while locked.** Volume up, the camera key and the two music keys show the hint like any other key. A key assignment passes the lock only if its own flag says so (`FAK_GetFlagStatus`, flag 2). `IsUnlocked` says yes while any call exists, so during a call and while one rings every key works, volume included | el71 | Ghidra /EL71 `IdleUI_KeyHook` A066F064, `IsUnlocked` A08DD0BC; stock run with each key | from stock code, verified (emulator) |
| 27 | **Calls and the slider.** Opening it while a call rings answers; half-way silences the ring. Closing it in a call hangs up and locks, unless the sound goes to an accessory: then the call goes on. On the closed, unlocked phone a short END on the idle screen locks again. FW89 does none of these ([../stock-differences.md](../stock-differences.md)) | el71 | Ghidra /EL71 `CallUI_IncomingCall_OnKey` A0667BB2, `CSM_cc_call_onMessage` A05BD6C4, `IdleUI_HandleLongKey` A0671EB8 | from stock code; the END key verified (emulator) |
| 28 | **A key to ground counts alone until it is up.** The interrupt snapshots PORT0, then PORT2. In the states that a ground key's press enters (1, 3, 5), a scan whose PORT0 changed and isn't idle is dropped whole (`keypad_read_matrix` returns FE, `keypad_decode_matrix` returns), so a release that column 8 shows before columns 0-3 do presses nothing. FW89 had no such rule until 2026-12-29: on an owner's SL65 the right softkey ([4,10]) sometimes gave push-to-talk and a volume key, which are on its row ([4,2], [4,0], [4,1]). FW89 applies it per row, so that other rows' keys work while a side key is held | sl65 | Ghidra SL65v53 `keypad_irq_handler` A127E12C, `keypad_read_matrix` A1222EC4, `keypad_decode_matrix` A122216C | from stock code; the fix not yet seen on a phone |
| 29 | **The joystick sets a call's volume.** The table of keypad codes to UI codes gives up (0x3B) 0x26, down (0x3C) 0x25, left (0x3D) 0x28 and right (0x3E) 0x27. In an active call 0x25 and 0x26 open the volume window, as the volume keys' codes 0x0E and 0x0F do; in the window 0x26 and 0x0F raise the level by one, 0x25 and 0x0E lower it, and it closes after 2 s. Right opens the call's options, left does nothing. So on the phones without volume keys Up and Down are the volume. FW89 has the loudspeaker and mute on them and the volume on Left and Right | cx70; the table also c65, cx65, c75, m65, s65, el71 | Tables CX70 A0D7FC76, C65 A0D5C69A, CX65 A11FAAFA, C75 A09D2ADE, M65 A11FA52E, S65 A121439E, EL71 A0C5F5AE; CX70v56 `CallUI_ActiveCall_OnMenuKey` A171A55E, `CallUI_OpenVolumeCsm` A17247D0, `VolumeGui_OnKey` A0928286 | from stock code |

### The keys' names

Settings → Keyboard → Keys ([ui/README.md](../ui/README.md#keys)) calls the keys by these names. They are the usual
ones of the role (`KEY_LABELS` in `tools/boardgen/overlay.py`), or a board's own (`[key_names]` in
`boards/<board>.toml`, `R65_SIDE_KEYS` in boardgen for the SGOLD phones).

| Phone | Switcher's key | Others, beside END |
|---|---|---|
| EL71 | Music ([1,6]) | Play/pause ([2,6]), Voice memo ([2,10]), Camera, Volume up and down |
| E71 | none: END | Volume up and down |
| S75 | Browser | Music, Play/pause, Camera, Volume up and down |
| S68 | Push to talk ([3,10]) | Voice memo ([4,10]), Volume up and down |
| S65, S66, SP65, CX75, M75, CF75 | Browser | Volume up and down |
| C65, C6V, C72, C75, ME75, CX65, CX70, M65 | Browser | – |
| SL65 | Browser | Voice memo, Volume up and down |
| SK65 | none: END | Volume up and down |

- The EL71's schematic labels [1,6] DIRECT LINE and [2,6] MUSIC (fact 19). The interface never says
  "Direct line".
- The two side keys of the CX75, M75 and CF75 have the stock's codes of the camera and play keys
  ([sgold-board-facts.md](sgold-board-facts.md) facts 13, 14). FW89 has the volume on them.
- Whether a real SL65 has a Browser key is not known.

## FW89's driver

1. `input_init` reads END's level (fact 9) and the slider pins. Then it starts the keypad as the
   stock firmware does (facts 3–4, CON = 0x101, INT0 and INT3 at priority 2). The EL71's slider
   lines are attached with both edges (facts 13–14).
2. The INT0 and INT3 handlers read PORT0–2 and decode them through boardgen's tables: matrix keys
   from their column, ground keys and END from column 8 (fact 6). The key set is queued with its
   time.
3. `input_wait` (one consumer, the `/dev/keys` thread on NuttX) turns key-set changes into press and
   release events. If END was down at start, END stays out of the key set until it has been seen up
   once; there is no event for that first release. It also adds a long event 700 ms after each press
   (`doc/ui/tokens.json` motion.longPressMs). Repeats come 500 ms after the press and then every 150
   ms, for every key but END.
4. The slider's debounce time is board data: 97 ms on the EL71 (fact 15), none on the SL65
   ([sl65-slider.md](sl65-slider.md) fact 8). An edge disables both lines. Once the time is over they
   are re-enabled, then the levels are read, and a slider event carries them if they changed.
   `input_slider_position()` takes levels 1 as open, 2 as closed and 3 as between the ends (fact 21);
   0, which the stock drops as an error, changes nothing. What the UI and powerd do with the position:
   [ui/README.md](../ui/README.md#keypad-lock), [powerd.md](../powerd.md).
5. 100 ms after `input_init` the input thread reads PORT0–2 once (fact 20) and keeps the keys held
   then for the whole boot (`input_held_at_start`). Scans queued before that wait, with their times,
   so a held \* is never reported. END let go before the controller ran raises no scan: this read
   sees it up. A held \* stays out of the key set until released
   (`input: * held at start, ignored until released`, then `input: * released`). The UI starts that
   boot at 104 MHz when \* was held (`cpu: * held at power-on, 104 MHz this boot`), without changing
   the saved Processor choice. Nothing waits for the read.
6. `/dev/keys` gives every open file its own queue of `struct input_event` records
   (`<platform/input.h>`). On a full queue the oldest event is dropped. `fw89 key-log` on the serial
   console prints them.

## Emulator notes

- `emu.py key` sleeps in wall-clock time, but emulated time doesn't keep pace with it: it runs ahead
  while the phone idles and falls behind under load. A test must wait for the phone's own output
  (the release line) before the next step; `test/emu/key_log.py` does.
- The EL71's slider can be moved in the emulator: it is a sensor on both pins (`siemens-el71.toml`
  `[peripheral.SLIDER]`): `emu.py mon NAME qom-set /machine/peripheral/SLIDER open false`. Its pins are
  low at their end of the travel, so open is levels 1 and closed 2, as in fact 21.

## Open questions

- Where OPEN_CLOSE_SW2 (pin 39) comes from (fact 15; board-el71.md facts 12, 14).
- CON's field meaning on hardware (fact 5), and the stock timer tick length (fact 15).
- Whether real hardware raises INT0 only on a change, as the emulator does (fact 7). If it raises it
  on every rescan, events don't change, but there would be one interrupt every 100 ms while a key is
  held.

## To test on a phone

- **EL71 slider:** `fw89 key-log` with the slider opened and closed: the levels must be 1 (open), 2
  (closed) and, held half-way, 3.
- With "Always lock" set, close the phone with an app open: "Keypad locked", the idle screen, dark after
  3 s, no light under the slider. A key lights the screen, the next shows "Press END or open the
  slider". END, then the left softkey: unlocked, still closed.
- Open it: lit, keypad included, unlocked, the app still in the switcher.
- The same during a song and a call: both go on. In the call the side keys set its volume and END
  ends it, with the slider closed.
- Closed and locked during a song: the volume and play/pause keys only show the hint; a headset's
  button and a Bluetooth headset's keys work.
