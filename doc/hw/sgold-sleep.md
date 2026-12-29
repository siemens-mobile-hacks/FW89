<!-- SPDX-License-Identifier: MIT -->
# SGOLD deep sleep (SCCU)

How the 16 SGOLD stocks stop the oscillator while they wait. The hardware is the PMB8876's
([clocks.md](clocks.md) facts 27-52, cited here as "clocks fact N"), the way there differs. TCM addresses
are the S66's (its routine's copy in the flash is at A0093638). `clear`/`set` name bits of the register.

Dumps: S66v34, S65v58, SP65, CX65v50, CX70v56, M65v58, C65v56, C6V, C72v22, SL65v53, SK65v50, C75v24,
CF75v23, CX75v25, M75v25, ME75v22; CX75v13 as a second version. `tools/re/stock_sgold_sleep.py DUMP...`
runs each dump's routine and compares its register writes, cache steps and waits with facts 7 to 13, for a
full, an early, a late and an abandoned sleep: all 17 agree. `--elf` does the same with FW89's.

| Group | Phones | Routines |
|---|---|---|
| A | S66, SP65, CX65, C6V, SL65, SK65 | one |
| B | S65, CX70, C65, M65 | two, chosen by a strap (fact 6) |
| C | C72, C75, CF75, CX75, M75, ME75 | two, chosen by the same strap |

## Facts

| # | Fact | Source | Confidence |
|---|---|---|---|
| 1 | **Set-up** (`init_sccu`): SCU_CLC = 200, SLPCTRL = 20 (HWACTDI), HWWAKEUP = 00011700 (RTC, KPD, SIM, EXT, ICU), SPCR = 0 on the groups A and B and 40 (DREN) on C, WAIT = 0001003F, handler for VIC line 63, WAKE_SRC \|= 1000, \|= 4000. The EL71's two further SPCR writes (clocks fact 34) are missing. | S66 A14B7850-A14B78A8; the same literals in all 16 (S65 A12AE054, C75 A088DC14, ...) | from stock code |
| 2 | **The calibration** is the EL71's: restart (SLPCTRL &= ~4, &= ~8, &= ~1, \|= 1), good with REFEN and REFERR clear, REF bit 23 set and REF & 1FFF above 10. | S66 `sccu_calibration_restart` A14B7A0C, `_ok` A14B7A44, `_failed` A14B7A88 | from stock code |
| 3 | **Before a sleep** (`ddps_deep_sleep`): (a) the veto word & 74C7F785 must be 0 (fact 4), else a plain wait with the CPU's divider; (b) the least of three clients' frames, layer 1's less 2; (c) **below 16 frames no sleep** (the EL71: 8), but the divided wait; (d) TPU_SRC1 off (SRE cleared, CLRR); (e) one wait, then TPU_SRC0 must be pending **and no DMA channel active**, else no sleep; it is cleared; (f) the routine with the frames less 1; (g) every client gets the result + 1; (h) TPU_SRC1 on again; (i) veto bit 30 set, which layer 1 clears before each sleep. | S66 A14A0EF8-A14A0FCC, `ddps_get_min_sleep_frames` A14A0E70, `sleep_wait_frame_irq` A14B78E0, A14B79CC, A14B79EC; the limit 10 (hex) in S65 A1246D30 and C75 A07D220C | from stock code |
| 4 | **What forbids it**, by bit: 0 and 2 the clock domains 0 and 2 above their lowest state; 7 a DMA channel allocated; 8 and 9 two clocks of the CGU (`clock` setters A1257B8C, A1257BDC); **10 the DSP's clock on**; 12 USART0; 13 USART1; 14 the add-on USB; 16 the display interface; 17 the sound interface (A2I) and the display's second client; 18 a PWM channel open: the ringer (`PASIC_MonoControl` A10088D8, `StereoControl` A10089C8) and lights on a PWM (`light_start_pwm_channels` A0C5C6B8). The motor and the lights on the PMIC's own sinks have no bit; 22 I2C before its set-up; 23 GPTU1 running; 26 the PMIC's ADC in use; 30 layer 1. 15, 28 and 29 have no owner in the code read. A driver holds its bits while it asks for a clock (`clock_cpu_vote` A12577DC). | S66: names and masks at the calls of `clock_alloc_client` A12577A8; `dma_channel_alloc` A1130A48, `pwm_open_channel` A10A36A0, `gptu1_timer_clock_on` A15316A0, `amc_adc_power_switch` A105AF0C, `clock_set_dsp` A1257C2C, `i2c_hw_init` A1131B60. The same mask in S65 (A1246D18) and C75 (A07D21F4) | from stock code |
| 5 | **The clients**: the PMIC's watchdog (from 600 ms after the last toggle it toggles first and allows 476 frames, else (2 200 000 us - elapsed) / 4615), the OS tick (frames to the first timer less 2) and layer 1. | S66 `init_ddps` A14A1248, `pm_wadog_sleep_frames_allowed` A140C808, `nu_tick_sleep_frames_allowed` A082EFDC | from stock code |
| 6 | **Which routine** on the groups B and C: bit 5 of the straps ([sgold-hwid.md](sgold-hwid.md) fact 4, the RF type). Set: the second routine, otherwise the first. Group A has only the first, whatever the strap. | S65 `A1246D48` (byte A86CB960+2C, written at A125355C), C75 A07D2224 (A84F2D40+2C, A07DDBE8) | from stock code |
| 7 | **The way in**, the same in all: D-cache cleaned **and invalidated** (c7, c14, 3; the EL71 only cleans, c7, c10, 3), off, the same again, write buffer drained; CGU_CON1 clear 03700003; CGU_CON2 = (CON2 clear 30000300) set 7; TDMINI = frames - 1; SLPCTRL set 2; wait until SCCUCLKSTA bit 1 is 0; CGU_CON1 clear 00030000; **SDRMREF0 set 1000, wait for bit 11, clear 1000**; CGU_SRC clear 1000, then set 4000; SCCTRL set 1; wait until SCCUCLKSTA bit 0 is 0, at most 10 000 polls; CGU_OSC clear 1F1F; **second routine: CGU_CON1 = 01110001**; drain, wait for interrupt (a function at TCM 1400 that jumps away and back first, so that the wait at 1414 is fetched). | TCM 150C-16A0 | from stock code; the S66's traced |
| 8 | Against the EL71 (clocks fact 31): the SDRAM goes to sleep only after the GSM clock has stopped and fSYS is on the oscillator, not first; CON2 clears the mixed-signal clock's and the divider's bits instead of setting them (1000E177 becomes 0000E077, the EL71's 3000F377). | trace of S66v34; TCM 153C-1548 | from stock code + trace |
| 9 | **The way out, common start:** SCCTRL set 2; wait for SCCUCLKSTA bit 0; **second routine: 45 empty loops, CGU_CON1 = 0** (a constant, not the value found); CGU_OSC set 1, wait for CGU_STAT bit 13, set 100, then the saved value; CGU_CON1 set 00020000 (the EL71 sets the saved bits). | TCM 16A4-16EC; S65 A0093B80, C75 A0093E50 | from stock code |
| 10 | **Groups A and B then:** SDRMREF0 set 400, wait for bit 9, clear 400; D-cache invalidated and on; WAKE_SRC pending: set 4000 and wait for interrupt; TPU_SRC0 not pending (woken early): SLPCTRL set 8, wait for SCCUCLKSTA bit 1; the saved CON1 then CON2 (A), CON2 then CON1 (B). | TCM 16F0-175C; S65 A009398C | from stock code |
| 11 | **Group C then:** WAKE_SRC pending: set 4000, and with bit 10 of the saved CGU_OSC set (208 MHz) four empty loops, CON1 set 00400000, CON2 set 1370; wait for interrupt; TPU_SRC0 as above; the saved CON2 then CON1; SDRMREF0 set 400, wait, clear; D-cache on. So on these the SDRAM sleeps until the frame interrupt. | C75 A0093BDC-A0093C84 | from stock code |
| 12 | **The end, all:** CGU_SRC set 1000, then set 4000; the result is TDMOUT + 1. | TCM 1760-1778, 1674 | from stock code |
| 13 | **Given up** (the CPU's clock still there after 10 000 polls): SCCTRL set 2, wait for bit 0; A: SDRAM awake, CON1, CON2; B: SDRAM, CON2, CON1; C: CON2, CON1, SDRAM; then D-cache on, CGU_SRC on, SLPCTRL set 8, wait for bit 1, TDMOUT + 1. | TCM 15FC-167C; S65, C75 the same place | from stock code |
| 14 | **How the stocks sleep, camped, no cable:** the S66 first at 11.88 s, 532 sleeps in 175 s, 70.4 % of the time with the oscillator off, 15 to 96 frames asked, median 50; 529 slept in full. With a data cable none. The S65 (from 12.78 s on, 314 s) 698 sleeps, 83.5 %, median 95; the C75 (from 12.43 s, 344 s) 737 sleeps, 84.8 %, median 95; both with the first routine, as their strap in the emulator says. | traces of S66v34, S65v58 and C75v24, `--trace-io SCCU,CGU`, `--accessory none` and the default | trace |

| 15 | **The second routine's CGU_CON1 = 01110001** turns the AHB's clock off, puts FPI1 on the 32 kHz crystal and stops FPI2's oscillator source. So only the TCM can be read while it waits, and the routine has to run there. | the fields of `CGU_CON1` in the bsp; TCM 1694 in C75 | derived |
| 16 | **The EBU's clock at a sleep is the AHB's** (CGU_CON2 bits 4 to 6 = 7), from 1.7 s after the start on, by the clock domains' code (A082DB18): at all 423 sleeps looked at. | trace of S66v34 | trace |

## FW89's differences

- The EBU runs from the PLL at the start ([sgold-s66-clocks.md](sgold-s66-clocks.md)); the first sleep puts
  it on the AHB as in fact 16, and 208 MHz puts it back on the PLL.
- No sleep at 208 MHz, so fact 11's branch for it is missing: FW89 goes back to 104 MHz when the screen goes dark.
- FW89 also stays awake with the motor on, the keypad lit, a flash or card operation running, USB on, and
  while the Bluetooth controller is awake ([bluetooth-stock.md](bluetooth-stock.md#bluemoon-sleep)).
- Fact 3's "TDMOUT + 1" is counted by `platform/cpu`, not returned by the routine.

## Open

- What the second routine's CGU_CON1 = 01110001 does to a phone of the other RF type. The emulator
  ignores it, and has neither caches nor self-refresh: it proves the order, not the memory's part.
- The owners of the veto bits 15, 28 and 29.
- CX75v13 has only the first routine, with group C's steps; FW89 follows the newest version.
