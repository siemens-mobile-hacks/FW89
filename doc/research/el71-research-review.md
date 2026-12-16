# EL71 research review (2026-12-14)

A review of `/workspace/reference/EL71 slop research`, an AI-written research dump made while
porting Symbian to the EL71, checked against FW89 and, where possible, against the stock EL71v45
firmware (Ghidra `/es89/EL71`). The dump is not a source of facts: treat every claim below marked
**unverified** as a lead. A claim becomes a fact only when it is written up in `../hw/` with its
addresses.

Status: **verified** means checked in stock code at the addresses given. **unverified** means only
the research says so. **n/a** means a protocol requirement, not a stock fact.

## High priority

### 1. The stock firmware does run a charging algorithm (battery safety)
- **Done 2026-12-14** (D98): the state machine is verified and written up in
  [charging.md](../hw/charging.md) facts 28–41; facts 15, 20, 22 corrected. Verified there: the
  2160-check (3 h) deadline, 4150 mV full, the 4250 mV guard over more than 10 checks (only in the
  idle states with an accessory flag), the 4100/4200 mV band, the pulse target 4200 mV less the
  corrections (at most 4240). **Charging on since D98 (owner's decision):** the EL71 follows
  the stock exactly (`services/powerd/src/charge.c`, `platform/power/charger.c`), with stricter
  faults. The other phones are refused until T3.5c decodes them. There is no bench measurement;
  stock parity replaces it.
- **Follow-up 2026-12-14** (charging.md facts 42–48): decoded counter Q (AMC health, 100
  normally), the charger class (a wall charger is class 1 from IRQ_STATUS_1 bit 0 alone), the
  battery row (by AKKU_TYP; every row has the same thresholds) and the stock's use of codes and
  bits (code 5 clears bit 7: no programmed limit). A wall charger at idle between 20 and 40 °C
  board temperature takes the pulsed path at code 5; outside that range, the stepped path at
  400 mA. Facts 49–51 then closed the rest:
  - layer-1 state 0x10 is a dedicated channel, seen in a stock call on the emulated network;
  - the measured-current index doesn't reach the state machine;
  - the guard runs only with the accessory supply on.

  Open, and not blocking: the PMIC's own current with code 5, and what charges with
  PM_CHARGE_UC low.
- FW89: [charging.md](../hw/charging.md) facts 15, 20 and 22 say only the USB stack sets a charge
  current and nothing switches charging by voltage, temperature or time.
  `platform/power/charger.c:80` holds PM_CHARGE_UC (GPIO44) low forever.
- Stock, **verified** call chain: charger regulator output `FUN_a01ab5bc` calls a callback at
  `*(A8E09978+0x10)`. The callback A061DB70 goes through A06F04E0 to `acc_phy_power_set_usb`
  (A04CD120), which posts message 0x1B5A to 0x3F00. That reaches `acc_phy_power_on_message`
  (A04CD810), which calls `PASIC_SetChargeCurrent` (A04FB884), its only caller. The accessory
  controller `FUN_a0541bc4` (ref a0541928) hands that callback to the standard charger, USB,
  limited USB and the car kit. It is not USB only.
- **Unverified** FSM constants from the research: a deadline of about 3 h (2160 intervals),
  4150 mV "already full", an overvoltage guard above 4250 mV counted over 10 cycles, a
  4100/4200 mV on/off band, and a pulse target of 4200 mV minus a correction.
- Change: correct charging.md (cite the chain). On hardware, measure the charge current with
  GPIO44 low and a charger plugged in. Then either port the stock FSM into powerd, or forbid
  leaving a charger connected unsupervised.

### 2. No battery-temperature gate on charging
- **Done 2026-12-14:** verified 2730/3180 (0–45 °C for the battery, taken as the board less
  3 K, A01B0DC8) and the 40 °C start margin (charging.md facts 33–34). powerd gates on it; a
  failed or missing reading stops charging (D98).
- FW89: `platform/power/temperature.c` reads the NTC. powerd never uses the result for charging.
- Stock, **verified** `FUN_a01ab304`: Tb = GetAkku(1,3). The window comes from the battery table
  (P+0x30, P+0x34) with a hysteresis of 50 (5 °C) after a failed check, and corrections at 2830
  and 3130 (0.1 K). The window values 0–45 °C, with charging starting only below 40 °C, are
  **unverified** (research).
- Change: with item 1, gate charging on this window. A stale or failed reading is a fault: stop
  charging, do not reuse the last value.

### 3. AFC is never tracked after the first lock (GSM, hardware)

- **Open 2026-12-15** (no change; [gsm-gap-list.md](gsm-gap-list.md) gap 4). The emulator's AFC
  output has no effect ([emu-gap](../emu-gaps/2026-12-06-afc-no-effect.md)), so a loop can only
  be checked on the host and on hardware.
- FW89: `hal_afc_set` is called only from `afc_start()`
  (`third_party/siegsm/platform/gsm-l1/l1_sched.c:87-91`). The FCCH frequency error is only
  reported (`l1_sync.c:187,205`). This is listed as open in telephony-plan.md:135.
- Stock, **verified**: the SCH handler a0a6bc22 calls a0a6bfd4 and then a0b214d8, which adds to
  the sum and count at a8f1d66c/a8f1d670 and posts to the estimator a0bb499c. The staged tracker
  a0bb3964 is called from a0b2110a. The PI stages and the EEFULL 5437 parameters (63, 4, 2) are
  **unverified**.
- Change: a bounded, logged AFC loop through the EELITE 306 curve. The 16-sample learning
  write-back to EEFULL (a0bb2fca) comes later and needs the owner's decision, because it writes
  calibration data.

### 4. Frame timing is never corrected after the SCH (GSM, hardware)

- **Open 2026-12-15** (no change; gap 5). Checked again in Ghidra: A0A6BC22 calls A0A6BFF4 with
  0x1ADB + equaliser position − reference (A0A6BFF4 takes the frame as 10000 + that, mod 10000).
  FW89's 16266 is 10000 + 6266, so its constant already holds position − reference = −11; the
  emulator's positions (−60..3 in FW89's searches) would move the frame by a few bits only.
- FW89: `l1_sync.c:334` always uses `L1_AFTER_SCH_TICKS` 16266. The SCH equalizer position is
  read (`l1_sync.c:340`) but only traced. There is no timing correction while camped.
- Stock, **verified**: a0a6bc22 cuts that frame with
  `a0a6bff4(0x1ADB + eq_position - sch_eq_reference)`. Whether the stock tracks timing on every
  normal burst is **unverified**.
- Change: apply the SCH offset, then add a bounded correction per frame from the serving cell's
  burst position. This relates to [gsm-l1.md](../hw/gsm-l1.md) open question 2, the 24-tick
  disagreement.

### 5. Dedicated and packet channels always use the BCCH carrier; hopping is refused (GSM)
- FW89: `src/l1.c:916-919` returns -ENOTSUP when `h != 0`. The assigned ARFCN is never passed
  to L1. The TCH, SDCCH and PDCH windows all use `l1.cell` (`l1_tch.c:164-169`,
  `l1_camp.c:422-442`, `l1_pdch.c:445`). DM_FREQ_REQ is unsupported.
- **n/a** (TS 44.018 / 45.002 6.2.3). It works only because the emulator cell has one TRX. Most
  real networks put these channels on other carriers, and many hop.
- Change: carry the band and ARFCN, then MA/HSN/MAIO, into DM_EST and PDCH, and choose RF slots
  per burst FN. Keep it independent of modulation, because EDGE will need it too.

### 6. EL71 panel detection is missing
- **Done 2026-12-14:** verified (bytes equal the clean v45) and written up as display.md facts
  68–69, with the stock trace. `hal_dif_panel_strap()` reads the six-step strap on the EL71 and
  E71, `display_init()` logs it (`display: panel strap 0x.. (cd .. d0 .. d1 ..): type <n> <panel>,
  sub <n>`) and refuses types 1 and 3 with an error; `fw89 display-info` shows the value. The
  E71 (HWID 0x2D) uses the 0x27/0x2D table. The emulator reads 0x00 (type 2, sub 1):
  [../emu-gaps/2026-12-14-el71-panel-strap.md](../emu-gaps/2026-12-14-el71-panel-strap.md).
  Owner: please send the `display: panel strap` line from your phone.
- FW89: `platform/display/display.c` `detect()` probes only on the S75. The EL71 always gets
  `panel_jbt6k71`. The panel id read returns 0 on hardware ([display.md](../hw/display.md)
  fact 47).
- Stock, **verified** `lcd_detect_controller_type` A060BDA4:
  - HWID 0x24 always gets type 0. HWIDs 0x27, 0x28 and 0x2D are probed.
  - The probe reads CS1 while CD, D0 and D1 are driven 0 then 1, with `NU_Sleep(4)` after each
    change.
  - For HWID 0x28 the result is type 1 (EPSON L5F30007T), type 2 (JBT6K71, descriptor A0871B80,
    id 0x41) or type 3 (EPSON PD161971A), plus a sub-variant at `DAT_a8ea9224`.
- Change: add the strap read to `hal_dif_panel_strap()` and log it. Refuse a panel that has no
  driver, with a clear message. Ask the owner for his phone's strap value. If the emulator
  returns a fixed strap, file an emu gap.

## Medium priority

### 7. Supply faults are only logged
- **Done 2026-12-14:** powerd latches overvoltage, short and unexpected charging as faults
  (`powerd_battery.charge = FAULT`, `.charge_reason`), the UI shows "Charging fault: unplug";
  PM_CHARGE_UC goes low with them (D98). Verified: the 216-tick retry delays setting CHARGE_CONTROL
  bit 3 after a short and doesn't concern charging; the stock ignores the overvoltage event and
  has its own software guard (charging.md facts 36, 40).
- FW89: on a short, unexpected charging or overvoltage, `charger.c:54-63` only clears bit 3 and
  logs.
- Change: powerd publishes a charger fault on BUS_TOPIC_BATTERY (UI icon 104). If FW89 drives
  charging (item 1), it drops PM_CHARGE_UC on these faults. The stock's software overvoltage
  guard and its 216-tick short retry are **unverified**.

### 8. JBT6K71 sleep and off are not the stock sequence
- **Done 2026-12-14:** verified and written up as display.md facts 70–72 (the descriptor slots
  are A0871BB4 for A077E410 and A0871BC8 for A077E8BC). `jbt_off()` (power-off, via
  `display_off()`) and `jbt_sleep()` (deep standby and wake-up) are the stock sequences; the
  LCD0 traces of `power_test.py` and `display_test.py` check them. Case 0's "after deep standby"
  branch is unreachable in the stock code (fact 72).
- FW89: `jbt_sleep()` in `jbt6k71.c` is marked "Not from the stock firmware". It runs on every
  power-down (`platform/power/power.c:171`).
- Stock, **verified**: the off slot A077E410 calls A077E240:
  1. `restore_regs` (A077E1CC).
  2. 0x01E = 0x000A.
  3. 0x100 = F7EE, F012, E011, C011, with 50 ms after each.
  4. 0x100 = 4010, then 25 ms.
  5. 0x100 = 0010.
  6. `lcd_sleep(5)`, then reset low.

  Deep standby is case 5 of A077E8BC: the same ramp, then 0x6FF = 0 and 0x000 = 0. Case 0 is
  the wake-up: restore_regs, 10 ms, then the reinit. The research gets these function names
  wrong.
- Change: use these sequences and close display.md's open question.

### 9. FW89 accepts any sync result (GSM)

- **Open 2026-12-15** (no change; gap 6): the check is in A0A6BC22, which also sends
  `dsp_fc_init(1,0x23,…)` again when it fails; FW89 has the same retry (`fbsb_retry`).
- FW89: any FCCH result with status 2 and any SCH with status 0 is accepted
  (`l1_sync.c:271,351`).
- Stock, **verified**: a0a6bc22 rejects |freq| > 0x167 (359) and re-runs `dsp_fc_init(1,0x23,..)`.
  The adaptive threshold clamp of 111..125 (a0a6bacc) is **unverified**.
- Change: reject the result and retry the FCCH search above 359.

### 10. Neighbour cells are measured for level only (GSM)
- FW89: `l1_camp.c:138-163` produces RXLEV only. Neighbour SCH and BSIC are never decoded, and
  the RXQUAL source is open ([gsm-l1-dsp.md](../hw/gsm-l1-dsp.md) open question 5).
- **n/a** (TS 45.008 6.6.1 and 7.2 require BSIC for reselection and for reports). The stock
  path is **unverified**.
- Change: decode neighbour SCH in idle frames and find the RXQUAL word.

### 11. Key clicks are PCM beeps; the stock firmware uses the PMIC click
- FW89: `services/audiod/src/pipeline.c:425-455` mixes an ARM sine into PCM, so every key press
  opens the DSP PCM graph. `route_script.c` has `OP_CLICK` (register 0x46), but no driver uses
  it for key presses.
- Stock: emulated trace in [pmic-stock-writes.md](../hw/pmic-stock-writes.md):71-75
  (0x42 = 08/0A, 0x44 = 62, 0x46 = 67). The caller is **unverified** in Ghidra.
- Change: a PMIC key-click path for the EL71. Keep PCM beeps for confirm, error and warning.

### 12. Beeps and tones are dropped while MIDI plays
- FW89: `services/audiod/src/player.c:771` ("no beeps over the synth"). PCM and MIDI refuse each
  other with -EBUSY.
- Effect: Java games lose `playTone` over a MIDI soundtrack, and key beeps go silent.
- Options, cheapest first:
  - Item 11 covers key clicks.
  - Java tones play as an extra voice on the synth (`midi_from_tones`).
  - Mix PCM into the 32 kHz MIDI graph, which is a large job. Lessons from the research,
    **unverified**: keep the rate selector at unity, do not pre-shift samples, and use the
    stereo DCONF script. A4 played at 659 Hz until it was scaled by 32/48.

### 13. BRF6150: no service pack, no baud change, no HCILL
- FW89: [bluetooth.md](../hw/bluetooth.md) says no vendor patch or baud change is sent. Without
  HCILL the chip cannot sleep.
- Research: the stock sends vendor command 0xFF36 for 921600 baud, then a TI script, ending
  with `01 0c ff 02 01 01` (HCILL). The script location given (fullflash 0x8195C0, length
  0x2D35) is **contradicted**: A08195C0 reads as zeros and flags, with no header.
- Change: find the real script source from the callers around A05348FC and record it in
  bluetooth.md. Plan to replay it from the user's fullflash at build time, the same rule as
  for DSP data.

### 14. EL71 card detect depends on card power
FW89 already handles this: `FW89_BOARD_CARD_CD_NEEDS_POWER`, `KEEP_VCC`, and an emu gap
filed 2026-12-06. Three risks remain:
- **A card swap during `sd_probe` is missed**, because CD is masked there. Fix: compare the CD
  level before and after the probe.
- **No probe after an I/O error.** Fix: run `sd_alive()` and re-probe after an I/O error, and
  when the card is opened after an idle period. This is how the stock finds cards; it never arms
  CD on HWIDs 0x28 and 0x2D.
- **Unmeasured on hardware:** the extra sleep current from keeping the LP3985 on, and whether an
  empty slot's DAT3 line floats.

### 15. FFS rename and replace are not atomic (report, do not work around)
- Research (**unverified**):
  - In the replace-cuts probe, power cuts at steps 6–14 lose the destination file.
  - The sieffs docs give the wrong continuation for stock op 4 replay (A05694F8): 0xA05687F8
    instead of 0xA05686F8.
- Change:
  - Write `tmp/sieffs-report-rename-journal.md` if the issue is not already reported.
  - In FW89's own config readers, fall back to `.bak` or `.tmp` when the target is missing.
  - Test that names longer than 126 characters and paths longer than 256 units give
    ENAMETOOLONG.

## Low priority

16. **Done 2026-12-14:** verified, the stock subtracts one clamped offset from channels 0–5, the
    battery included (battery.md facts 11, 30); FW89 now clamps its offset to ±30.
    **ADC offset**: `platform/power/battery.c:357` takes an unclamped offset from the battery
    channel's own pair. The research says the stock firmware subtracts one offset from every
    channel. That offset comes from channel 4 and is clamped to ±30. This is **unverified** for
    the battery channel. Clamp the offset, or show on hardware that the two methods agree.
17. **Still unverified 2026-12-14** (no datasheet); kept as an open question in charging.md
    (fact 22, "What charges with PM_CHARGE_UC low").
    **PMIC trickle charging**: the research cites the D1094ED datasheet §11.1.2.6: trickle below
    3.2 V at 20–100 mA, a one-hour limit, and a stop above 10 V input. If that holds, it answers
    part of charging.md open question 3. **Unverified.**
18. **RACH mask**: `l1_camp.c:78-87` allows RACH only at T3 14..36 on every CCCH configuration,
    as a workaround for the emulator BTS. Limit the mask to combined CCCH, or put it behind an
    emulator flag, and file the BTS behaviour as an emu gap.
19. **Late frame IRQ and late window commit** are not detected (`l1_sched.c`). The research's
    deadlines are **unverified**: COUNTER > 2166, INT1 + 900 and counter + 100 (timing.md). Add
    counters to `fw89 radio`. This is needed before the hardware latency budget can be judged.
20. **PM_RF2_EN** is raised at `hal/src/rf/rf.c:252` and never lowered. Release it, together with
    the VRF rails, on L1 stop and flight mode: analog off first, then the GPIO. The stock order
    is from the research (a0b20f8e) and is **unverified**.
21. **RXLEV without AGC calibration** (`l1_sched.c:55-70`) is provisional. Mark these levels as
    uncalibrated.
22. **Multislot, CS-2..4 and EDGE**: keep timeslot and coding fields per slot in the L1 interface
    now. `rlcmac-gprs-sns.patch` stays undoable.
23. **Card timeouts**: CMD1 and ACMD41 use 1 s, against 5 s in the stock firmware (verified,
    [mmci.md](../hw/mmci.md) facts 7 and 22). Raise the timeout to 2–5 s. Consider stepping the
    clock below 12 MHz when errors repeat; the stock's step-down retry at A04DE2D0 is
    **unverified**.
24. **Card power-down when idle** (if ever added): compare the CID and a CRC of sector 0 before
    resuming. Write this rule into mmci.md.
25. **Display DMA timeout** (**done 2026-12-14**): the stock has no timeout at all; it waits on
    "DISPLDMA" forever (display.md fact 74; the dump's 100 ms is the Symbian port's own policy).
    FW89: the UI waits 100 ms, then `display_recover()` stops the channel, sets the DIF up again
    and the UI redraws the whole screen.
26. **Flash map**: add a test that `/data` never covers A3F00000–A3F3FFFF or EXIT (A3FC0000).
    Also check that the Intel 887E path does not apply the M18 program-region rules unless the
    chip's CFI declares them.
27. **MIDI voices-off** releases only voices with index % 4 == 0. This matches the stock firmware
    (**verified** A06E37EA) and is harmless while the route closes right after the stop. If the
    route ever stays open, release every sounding voice from the synth's voice table first.
28. **MIDI pan direction**: the research says the DSP treats pan 127 as left. If so, FW89's own
    drum pan table (`lib/midi/src/synth.c:105-125`) is mirrored. Check with one emulator run
    using CC10 = 0.
29. **Amplifier off at stream open**: count the 0x42 writes per stream in a PMIC trace and compare
    them with pmic-stock-writes.md:103-104.
30. **EL71 VSYNC** (**checked 2026-12-14**): the check drives DIF_VD (100) and reads GPIO 108;
    it fails in the emulator, so there the stock has no frame sync. On hardware: unknown
    (display.md fact 73). FW89 runs the same check at start and shows it in
    `fw89 display-info` (`vsync`) so the owner's phone answers it.

## Clocks, SDRAM and HWID (hwdet-firmware.md, dvfs-firmware.md, el71-hw-init.md)

31. **High: some clock evidence comes from a patched fullflash.**
    - In `/es89/EL71`, A054E788 calls a helper at A0084000, which sits in 0xFF padding. When the
      DSP has powered the PLL, the helper turns a 104 MHz request into 208 MHz.
    - The clean EL71v45 image has a plain `bic r0,r0,#0x700000` at A054E788 and 0xFF at A0084000
      (**verified**).
    - [clocks.md](../hw/clocks.md) fact 23 calls the helper stock code.
    - Facts 8 and 20 ("the stock EL71 runs 208 MHz about 2 s after boot", the evidence for D65)
      may come from the patched image.
    - Change: correct fact 23, re-trace the CGU on an unpatched copy, then restate the D65
      evidence. FW89's switch sequence still stands, because the stock switch routine at A054E810
      is not patched.
32. **Medium: SDCMSEL stays set at 208 MHz.**
    - `hal/src/boot/ebu.c` (313, 350, 386) writes `EBU_CON = SDCMSEL`.
      `hal_boot_clock_208()` (clock.c:71-80) never clears it.
    - The stock switch ends with the SCU_EBUCLC1 handshake that clears it (A054E558, **verified**;
      clocks.md fact 26 already notes the mismatch).
    - Change: end the 208 MHz paths with that handshake.
33. **Low, docs: the research's SDRAM values come from the bootcore.** `SDRMCON0` 0x208D1070 and
    0x00891C70, `SDRMOD0` 0x23 and the 5555/CAFE probe come from FUN_a0002578. Its only caller is
    `cgu_initialize_early` (A0017744), which runs only on bootcore paths (**verified**). The values
    in ebu-sdram.md stand. Add one line there: the bootcore probes two SDRAM geometries, so some
    EL71 boards may carry another SDRAM die. The early GPIO list (FUN_a00025f0) is also
    bootcore-only.
34. **Low: no PLL lock-loss interrupt.** The research says the stock arms CGU IRQ 0x41 and treats
    lock loss as fatal. **Unverified.** Verify it, then consider a logged panic.
35. **Low: the HWID read skips two pins.** FW89 doesn't read the BT and band-select pins (70, 72).
    They are worth adding to the board facts string. The E71 band check is **unverified**.

## Already right in FW89

- **Audio:** drain before close; saturating mix; ARM EQ; the wavetable handshake; the MIDI stop
  sequence; tempo 0; chunks other than MTrk; beep fades; exclusive DSP ownership.
- **Power:** RTC validity checks; the PMIC watchdog window; the bootcore service header; the
  turnoff reason; switching off on PMIC overtemperature; CHARGE_CONTROL protection; IRQ masks;
  the 3200 mV start threshold; the NTC table.
- **GSM:** AGC from EELITE 55/56/58/285; the AFC start value; transmit power and ramps;
  MS_TXPWR_MAX_CCH; timing advance; HD155153 telegrams. The research's "P0" chan_nr and SDCCH
  calendar bugs target upstream siegsm f09fc58 and are already fixed in FW89.
- **Not right: ciphering** (corrected 2026-12-15, [gsm-gap-list.md](gsm-gap-list.md) gap 1). No
  check had run on a ciphering network. Two faults are fixed: the key request was read without
  its header (algorithm = channel number, key empty) and A5/1 went to the DSP as 2 where the
  stock sends 1 (hw/gsm-l1-dsp.md fact 44, from a stock trace on an A5/1 network and Ghidra
  A0A74EAC, A0A75264). With them both FW89 phones register on A5/1 (`gsmnet_cipher.py`); on a
  ciphered channel the second block each way was still lost and the cell was lost afterwards.
  Found in the second pass of that day: the third frame word before each channel command was the
  constant 1 where the stock writes T1, and the DSP's cipher unit keys A5 with it
  (hw/gsm-l1-dsp.md fact 45, [T1 correction](../gsm.md#calls-and-ciphering), gap 21): registration is complete and a ciphered
  call reaches active; how the call then ends is in the [network results](../gsm.md#network-results). Also found: the
  modulator's set-up was one fixed table where the stock reads EELITE 65 (hw/gsm-l1-calibration.md
  facts 40–43, gap 20, fixed), and the stock's per-frame AFC loop, traced to its addresses and not
  ported (facts 44–46, gap 26).
- **Display, storage and BT:** DIF and DMA; the JBT6K71 init and mirroring; MMCI clocks and DMA;
  SDHC; CD polarity flags; forced FAT unmount; EELITE and EEFULL left alone; Intel and ST NOR
  command sets; BT pins and CLK32.

## Not reviewed

- Read only briefly: bkey.md and ram-32mb.md.
- Sampled, not read in full: el71-gsm-l1/ above the L1, that is RR/MM/GMM and packet. In FW89
  that part is Osmocom's.
- Skipped as Symbian-only: MTC/ISI, Starter, romlink, F32, avkon, midp-install, the E71 audio
  bugs, and DSP EQ and job-07 oscillator bugs that FW89's design avoids.
