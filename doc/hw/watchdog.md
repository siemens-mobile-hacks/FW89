# Watchdogs: SCU watchdog and PMIC window watchdog

## Summary

There are two watchdogs. Both are FW89's job from its first instruction.

**SCU watchdog (inside the PMB8876).** The boot ROM arms it 89 µs after reset with a 3.0 s
timeout. Neither the boot ROM nor the bootcore serves it, so **at the jump about 2.88 s
(emulated) are left**. The stock firmware switches it off about 0.1 ms after the jump and never
turns it back on. FW89 does the same, with the password sequence below, early in its start-up
code.

**PMIC watchdog (D1094xx).** This is a *window* watchdog on GPIO PM_WADOG (DSPOUT1, 0xF4300118).
The PMIC turns the phone off if the pin changes too late (TURNOFF_REASON 8, WATCHDOG_MAX_TIME)
or **too soon** (TURNOFF_REASON 7, WATCHDOG_MIN_TIME). The bootcore leaves the pin untouched.

The stock firmware:
- takes the pin over 0.34 ms after the jump: output, low, then high;
- toggles it every 2.2 s from then on;
- never toggles sooner than 450 ms after the last toggle.

The bsp toggles every 550 ms, validated on hardware.

**FW89:**
- drives the pin as one of its first actions;
- toggles it every 1 s from the tick interrupt during the boot, then at the stock's period from the
  watchdog thread's check (deadlines 2.18 s apart), inside the known-good range of 550 ms (bsp) to
  2.2 s (stock);
- never toggles sooner than 450 ms after the last toggle, except to switch the phone off.

The emulator models the PMIC watchdog with a window of its own choice (fact 23), so it shows a
missing or grossly mistimed toggle, not the real limits. Who serves it and what happens on a hang:
"FW89's policy" below.

Trace names are defined in [boot-handover.md](boot-handover.md#how-the-state-was-captured).
trace-el71 ran for 66.7 s of emulated time and trace-s75 for 161 s.

## Facts: SCU watchdog

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | Counter clock: 26 MHz / 16384 = 1586.9 Hz (WDTCON1.WDTIR = 0). The timeout is (0x10000 − WDTREL) ticks. | PMB8876 | bsp `lib/wdt.c:5-8`; emulator log `frequency=1586` | verified (bsp, hardware) |
| 2 | The boot ROM arms the watchdog 89 µs after reset. It writes WDTCON0 = 0xFFFC00F0 (password access), then 0xED6800F3 (modify access: WDTREL 0xED68, WDTLCK, ENDINIT). The timeout is 0x10000 − 0xED68 = 4760 ticks = **3.0 s**. | el71, s75 | trace-el71, trace-s75 (boot ROM PCs 004000A4, 004000B4; `[SCU]: watchdog scheduled counter=ED68 frequency=1586 duration=3001261035 ns`) | verified |
| 3 | At the jump the counter is at 0xEE27: 191 ticks (120 ms) are used and about **2.88 s** remain. Neither the boot ROM nor the bootcore serves it before the jump. | el71, s75 | gdb dump (`WDT_SR=EE270000`); trace (no WDTCON write between 89 µs and the jump) | verified (emulated time) |
| 4 | Register access: a *password access* writes WDTCON0 with WDTREL, WDTPW and ENDINIT kept, WDTHPW1 = 0xF, and WDTCON1's WDTIR/WDTDR copied into WDTHPW0. The *modify access* that follows writes WDTREL, WDTPW, WDTHPW1 = 0xF, WDTLCK and the new ENDINIT. ENDINIT = 1 applies WDTCON1 and reloads the counter. | PMB8876 | bsp `lib/wdt.c:35-54` | verified (bsp, hardware) |
| 5 | After a password access the watchdog counts from 0xFFFC, so the matching modify access has to follow within 4 ticks (2.5 ms). Run the sequence with IRQ and FIQ masked. | PMB8876 | bsp `lib/wdt.c:35-36, 56-66` | verified (bsp, hardware) |
| 6 | Switch-off sequence used by the stock firmware, IRQ/FIQ masked: WDTCON0 = 0xED6800F1 (password); 0xED6800F2 (modify, ENDINIT = 0); WDTCON1 = 0x00000008 (WDTDR); WDTCON0 = 0xED6800F8 (password, WDTDR copied into bit 3); 0xED6800F3 (modify, ENDINIT = 1). Afterwards WDT_SR.DS = 1 (disabled). This is the same sequence as the bsp's `cpu_wdt_disable` (`lib/wdt.c:56-66, 82-84`). | el71, s75 | trace-el71 0.121010 s (PCs A07FD6xx–A07FD718); trace-s75 0.120987 s (PCs A03EA7xx); Ghidra /es89/EL71 A07FD628; gdb-post (`WDT_SR=FFFC0008`) | verified |
| 7 | The stock disables it 0.08 ms (emulated) after the jump, before any clock change, and doesn't write the SCU watchdog again during the traces. | el71, s75 | trace-el71 (66.7 s), trace-s75 (161 s): no WDTCON write after 0.2 s | verified (emulated) |
| 8 | Out of reset WDTREL is 0xFFFC, about 2.5 ms. Enabling the watchdog without programming a reload first resets the phone at once. The boot ROM programs 0xED68, so this does not apply to FW89 unless it re-enables the watchdog after a reset of the SCU. | PMB8876 | bsp `lib/wdt.c:113-114` | verified (bsp, hardware) |

## Facts: PMIC window watchdog

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 9 | The watchdog input is GPIO DSPOUT1 (pin 62, register 0xF4300118), named PM_WADOG. | el71, s75 | bsp `lib/data/board/siemens-pmb8876.toml:15`, `lib/gen/board_siemens_pmb8876.h:13`; trace (`GPIO_PIN62_PM_WADOG`) | verified |
| 10 | The PMIC records why it turned the phone off in TURNOFF_REASON (register 0x05): 7 = WATCHDOG_MIN_TIME (served too soon) and 8 = WATCHDOG_MAX_TIME (served too late). | D1094xx | bsp `lib/data/peripheral/pmic/D1094XX.cfg:49-50` | from stock code (register map reconstructed from EL71) |
| 11 | PMIC register POWER (0x0E): WDT_TIME in bits 1:0 (0 = 3 s, 1 = 6 s, 2 = 12 s, 3 = 24 s); POWEROFF is bit 2. All available PMIC reset dumps hold 0x10 there, so WDT_TIME = 0 ("3 s"). | D1094xx | bsp `D1094XX.cfg:97-103`; `qemu/hw/pmic/d1094xx` reset dumps | from stock code (names); verified (reset dumps) |
| 12 | The stock firmware doesn't write PMIC register 0x0E during the first 10 s, so the watchdog runs with the reset setting. | el71 | trace-pmic | verified (emulated) |
| 13 | **At the jump the pin is not driven.** Neither the boot ROM nor the bootcore writes 0xF4300118. In the emulator it reads 0x0000C100: software-controlled input with pull-down, output tristated (ENAQ). This is the model's reset value. | el71, s75 | gdb dump; trace (first write at 0.12127 s, from the stock firmware) | "not written" verified; value: model reset value |
| 14 | The stock takes the pin over 0.34 ms (emulated) after the jump: GPIO_CLC = 0x108, then DSPOUT1 = 0x00000D00 (software-controlled, output, low, push-pull; bit 11 set, meaning unknown), then 0x00000F00 (same, high). | el71, s75 | trace-el71 0.121270 s (Ghidra /es89/EL71 A04D1C08); trace-s75 (PCs A01CBFAC, A01CBFB8) | verified |
| 15 | A service is one toggle of DSPOUT1 bit 9 (DATA). The stock timestamps every toggle with STM_TIM0 at 1 MHz. | el71, s75 | Ghidra /es89/EL71 A04D1C74; trace | from stock code; verified in emulator |
| 16 | Stock service period: 2 200 000 µs. Measured toggles: el71 at 0.12127 (init), 2.32472, 4.52626, 6.72780, 8.93052 s; the first gap is 2.2035 s, then 2.2015 s. s75 is the same. | el71, s75 | Ghidra /es89/EL71 constant 0x2191C0 at A04D2018, A04D1F94; trace-el71, trace-s75 (32 and 75 PM_WADOG writes) | verified (emulated) |
| 17 | Stock minimum gap: the stock never toggles sooner than 450 000 µs after the previous toggle, and busy-waits until 450 ms have passed if asked to serve earlier. | el71 | Ghidra /es89/EL71 constant 0x6DDD0 at A04D1D3C, A04D1E3C, A04D1E90, A04D1EF4, A04D2034; wait at A04D2048 | from stock code |
| 17a | **The SGOLD stocks' minimum gap is 600 000 µs,** in the normal service and before a restart (constants 0x90000 + 0x27C0), on all 16 phones; FW89's SGOLD image keeps it too (`HAL_PMIC_WDT_MIN_US`). Their restart: [sgold-s66-power.md](sgold-s66-power.md#restart). | sgold | S66v34 A140C788, A140C8F0; the others' addresses in sgold-s66-power.md | verified (executed, emulated) |
| 18 | The stock also has a path that toggles the pin every 112.5 ms without end (constant 0x1B774). The stock enters it when its switch-off request fails and at the end of a fatal exit; both firmwares reached it at switch-off in the emulator ([pmic.md](pmic.md) facts 10–14). It breaks the minimum window, which suggests that serving too fast is used to make the PMIC switch the phone off on purpose. | el71, s75 | Ghidra /es89/EL71 A04D1ED4; S75 fullflash A01CC23C; stock traces | from stock code; verified (emulated); the purpose is an inference |
| 19 | The bsp serves the PMIC watchdog every 550 ms (toggle, guarded by elapsed time), validated on hardware. If the pin is not already a software-controlled output, it first sets it to output high; it keeps an existing output level because "changing it here can reset the PMIC". | PMB8876 phones | bsp `lib/wdt.c:91-110, 133-146`; `loaders/flasher89/src/platform.c:7` | verified (bsp, hardware) |
| 20 | One saved PMIC reset dump (D1094EC) has TURNOFF_REASON = 0x08. The source reads it as code 8 (WATCHDOG_MAX_TIME), but the register is a bit mask that the stock decodes 0x08 → 6 "by register" and 0x02 → 8 "watchdog max" ([pmic.md](pmic.md) fact 20), so the dump doesn't show a watchdog turn-off. Whether the register records watchdog turn-offs on real hardware is open. | D1094EC | pmb887x-dev's `unit/pmic/PASIC.md`, reset dump table (register 0x05); pmic.md fact 20 | verified (hardware dump: value); meaning corrected from stock code |
| 21 | Window: the minimum lies at or below 450 ms (stock never goes below it; bsp 550 ms works). The maximum lies at or above 2.2 s (stock period) and is probably 3 s (WDT_TIME = "3S"). The exact limits are not known. | el71, s75 | facts 11, 16, 17, 19 | inference |
| 22 | The stock toggles every 2.2 s, so the same edge direction comes back only every 4.4 s, which is longer than a 3 s maximum. If WDT_TIME = 3 s is right, then the PMIC counts both edges. | el71, s75 | facts 11, 16 | inference |
| 23 | The emulator models the PMIC watchdog with a window of 372 ms to 2954 ms; these limits are the model's, not a measurement of the chip. An SCU_RST_CON restart resets the PMIC model too, so the window can't trip across a restart. | — | `test/emu/sccu_sleep_test.py`; [emu gap](../emu-gaps/2026-12-11-restart-hides-pmic-window.md) | verified (emulator) |

## Facts: the stock's restart (SCU reset)

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 24 | **The stock restarts with a hardware reset through the SCU, not a watchdog.** Its reset routine (A07FD690, reached through A0549EBC with r0 = 0): IRQ/FIQ masked (A07FCA28); ENDINIT cleared by a password access and a modify access of WDTCON0 with ENDINIT = 0 (A07FD6D0, the fact 4 sequence); `SCU_BOOT_FLAG` (0xF4400078) = 0; `SCU_RST_CON` (0xF4400014) = 0, i.e. SWBOOT = 0, the boot configuration from the pins; then ENDINIT set again (reached only if the reset didn't happen). A0018434 writes the same two registers, clearing ENDINIT first only if it is set. | el71 | Ghidra /es89/EL71 A07FD690–A07FD6C8, A07FD6D0–A07FD71C, A0018434–A0018458; register names: bsp `lib/gen/pmb8876_regs.h` (SCU + 0x14 RST_CON, + 0x78 BOOT_FLAG) | from stock code |
| 25 | Its callers: A04D2794 stores a reason record (fact 31), runs A0548770 (fact 27) and A054875C (facts 28-30) and then the reset; A04D2794 is called by the stock's fatal exit (A04D22B4) and by A0549404, the stock's start-mode state machine ("restart into mode X"). | el71 | Ghidra /es89/EL71 | from stock code |
| 26 | The emulator takes a write of SCU_RST_CON while ENDINIT is clear as a hardware reset (`qemu_system_reset_request`, the next RST_SR with HDRST): every model is reset (CGU, EBU, GPIO, the flash), and the boot ROM and the bootcore start the flash's firmware again. Which blocks a real RST_CON reset resets is not known; the stock's own preparation (facts 27-30) puts the clocks and the flash timing back first, as if it couldn't rely on it. FW89's `hal_scu_reset()` (`hal/src/boot/wdt.c`) does facts 27-30 and 24. | el71 | pmb887x-emu `qemu/hw/ifx/scu/scu.c` (SCU_RST_CON write); `test/emu/restart_test.py`, `test/emu/power_menu_test.py` | verified (emulated) |
| 27 | **Before its reset the stock stops itself** (A0548770): IRQ and FIQ masked (A07FCA78, A07FCA98); all 159 VIC_CON registers 0 (A05485BC); a crash record copied into SRAM at 0x80040 (A04D2C34, stock-internal); D-cache cleaned (test-and-clean loop) and switched off (A07FD48C, SCTLR bit 2); I-cache off (A07FD3D0, bit 12); MMU off (A054695C, bit 0); DTCM disabled (A07FE4E0: bit 0 of the DTCM region register, read by A07FD250, written by A07FD25C). The stock sends the DSP nothing and leaves the PMIC alone. | el71 | Ghidra /es89/EL71 A0548770–A0548794, A07FE4E0–A07FE500 | from stock code |
| 28 | **PM_WADOG hand-over** (A04D1E5C, first in A054875C): if at least 450 000 µs have passed since the last toggle, toggle; busy-wait until 450 000 µs have passed since the last toggle (A04D2048); if the pin's DATA bit is then high, toggle again (to low) and wait another 450 000 µs. So **at the reset the pin is low and its last edge at least 450 ms old**, whatever the level and timing before: the reset's tristate (pull-down, fact 13) makes no edge, and the stock's take-over after the reset (low, then high, fact 14) makes its first edge at least 450 ms plus the boot time after the last one, outside the window's minimum (fact 21). Emulated: the pin set low (0x0D00, PC A04D1CAC) at 37.2639 s, the next step at 37.7139 s (450.0 ms). | el71 | Ghidra /es89/EL71 A04D1E5C–A04D1EC0, A04D2048; trace below | from stock code; verified (emulated) |
| 29 | **Flash and RF_CLK** (SRAM routine 0x8AA88, copied from flash A12E08EC; called by A0545A20 with IRQ masked): GPIO pin 59 (RF_CLK, 0xF430010C) = 0x100 (manual input), 0x500 (manual output low); EBU_BUSCON0 = 0x80520600 (asynchronous demultiplexed, 16 bit, CMULT 1, write-protected), EBU_BUSAP0 = the slowest timing; if a byte of the stock's flash table is non-zero (0x83BC4 on the EL71, 0x17 there) BUSCON2/BUSAP2 the same; RF_CLK = 0x2100 (input, pull-up), 0x100; a 100-iteration delay. BUSAP: **0xFFFFFFFF on the EL71, S68 and C81, 0x88F21000 on the S75**, whatever the dies. The same routine is at S75v40 A13A3FCC (table byte at 0x8317C) and in the owner's S68v31 at A10797CC (0x8267C). | el71, s75, s68 | fullflash disassembly at those addresses; trace below (EL71: BUSCON0/BUSAP0 and BUSCON2/BUSAP2 written, 37.7139 s, PCs 0008AA90–0008AAD4) | from stock code; verified (emulated, el71) |
| 30 | **Clocks**: then CGU_CON1 = CGU_CON2 = CGU_CON3 = 0 (A054E388, from flash, after fact 29): CPU, AHB, EBU, FPI, DSP and the rest on the 26 MHz oscillator, as the boot ROM finds them after power-on (boot-handover.md fact 15). CGU_OSC and CON0 (the PLL) are left as they are. Then fact 24's reset. | el71 | Ghidra /es89/EL71 A054875C → A054E388; trace below (37.7140 s) | from stock code; verified (emulated) |
| 31 | **Restart record location.** EL71v45 uses SRAM 0x80000 or 0x81000 (PMB8876 revisions above 0x10). Both checked S68 versions use 0x80000. These addresses overlap FW89's L1 page table. After switching the MMU off, FW89 clears seven bytes at each address. EL71, E71 and S68 RAM builds then write a normal-mode request (fact 34). | el71, s68 | EL71v45 A05488B0, A0548A1C–A0548A20. S68v31 A01FAC48, A01FACAC. S68v52 A01F8774, A01F87D8, A01F889C. FW89 `hal/src/boot/wdt.c` | from code |
| 32 | **Normal mode and restart data.** The normal power-key branch selects 0x12. A stock mode change can request (0x12, 0). On the hardware reset path, the writer includes the previous mode as well. See the versioned addresses below. | el71, s68 | EL71v45, S68v31 and S68v52 fullflash disassembly | from stock code |
| 33 | **END released across reset.** In both RAM restart traces below the stock firmware sampled KP_IN0 high after SCU reset. On EL71 the stock then requested PMIC switch-off. | el71, s68 | EL71v45 A05183C4, S68v52 A01CC4A8, GPIO 0xF4300020. EL71 PMIC register 0x0E | verified in emulator |
| 34 | **Normal startup with END released.** A valid request for mode 0x12 changes the post-reset outcome in otherwise identical stock-only controls. See the paired traces below. | el71, s68 | EL71v45 A0548AB4, A0549744, PMIC 0x0E. S68v52 A01FB554, A01FC1E4, PM_WADOG 0xF4300118 | verified in emulator |
| 35 | **The restart record also silences the turn-off record.** The stock never clears the PMIC's TURNOFF_REASON, which keeps its value through a restart. `system_reset` (A04D2794) writes 1 into bits 14-15 of the restart record. At the next start `exit_log_turnoff` (A04E6084) writes the turn-off's EXIT record only when those bits are 0 (no valid record: the power was off) or 2, and only when its mode counter isn't 0 or the last record's status is 0. The same code is at E71v45 A04DFCBC, S68v52 A01A0688, S75v52 A01DDDDC, S66v34 A1254A84 and SL65v53 A122A508 (115 to 128 of 134 halfwords equal), and `system_reset` at A04CC3CC, A018EC28, A01CE448, A126F594 and A1284114. FW89 keeps a mark of its own in uncleared SRAM (`hal_was_restarted()`), as its page table lies over the stock's record. | all | Ghidra /es89/EL71; `tools/re/locate.py` from EL71v45 | from stock code |
| 36 | **The radio is off before the reset.** The stock's own restart (`RebootPhone` A0549F38, called from its accessory process) goes down through the mode manager (A0549404), which ends layer 1 (`L1_Shutdown` A0987008) before it comes to fact 25's reset. In its trace the phone first signs off from the network: uplink windows up to 4.04 s before the reset. Then TGER is 8000C000 and 80004000, 3.94 s before it (PC A0A72572, A0A73F30): every window closed, no telegram, ramp or AFC write after that. The frame interrupt goes on until interrupts are masked, 0.45 s before the reset. FW89 does the same (`wind_down()` in `services/powerd/src/powerd.c`, for a switch-off, an update and a restart): sign-off, layer 1 stopped, the timing unit stopped (TPU_PARAM = 0), and the reset comes after the file systems' sync. | el71 | Ghidra EL71v45; trace of TPU, DSP, AFC and SCU on the built-in cell | verified (emulated) |

Trace of facts 28-30: the stock EL71v45 in the emulator, `emu.py start NAME --device siemens-el71
--flash $FW89_FULLFLASH_EL71 --trace-io SCU,CGU,EBU,GPIO --trace-time`, at about 30 s
`emu.py mon NAME "gdbserver tcp:127.0.0.1:PORT"`, then gdb sets CPSR 0x600000D3, LR 0xA0549EBC and
PC 0xA054875C (A0548770's CP15 steps aren't in the I/O trace) and detaches. The writes, in order:
PM_WADOG 0x0D00; 450 ms later RF_CLK 0x100, 0x500; BUSCON0 0x80520600, BUSAP0 0xFFFFFFFF, BUSCON2
0x80520600, BUSAP2 0xFFFFFFFF; RF_CLK 0x2100, 0x100; CGU_CON1/2/3 0; WDTCON0 0xED6800F9, 0xED6800F2;
SCU_BOOT_FLAG 0; SCU_RST_CON 0; then the boot ROM (WDTCON0 0xFFFC00F0, BOOT_FLAG 1, BUSCON0
0x80500600) and the stock starts again, takes PM_WADOG over and toggles it once. This trace skipped
the normal-mode request (fact 34). (Entering at A04D2794 instead ended in the stock's own reset stub
without a boot ROM pass, through its record check: not a usable path for the trace.)

### Restart data and the key decision (facts 31–32)

Read-only disassembly of EL71v45, the owner's S68v31 and the emulator's S68v52.
The two S68 builds were distinguished by their build strings and DSP streams
([board-s68.md](board-s68.md) facts 18, 78–79).

| Operation | EL71v45 | S68v31 | S68v52 |
|---|---|---|---|
| SRAM read / write | A05488B0 / A054893C | A01FAC48 / A01FACAC | A01F8774 / A01F87D8 |
| Payload decode / encode | A04D2520 / A04D25C0 | A018C32C / A018C3CC | A018E9B4 / A018EA54 |
| Select start mode / helper returning 1 | A0548AB4 / A0545C88 | A01FAE04 / A028EE40 | A01FB554 / A0290804 |
| Request normal mode / dispatch request | A0549F38 / A04D21A0 | A01FC278 / A018C1C8 | A01FC9D8 / A018E850 |
| Save requested mode and argument | A0549480–A0549490 | A01FB7C0–A01FB7D0 | A01FBF20–A01FBF30 |
| Hardware reset branch / prepare record and reset | A05496D4 / A04D2794 | A01FBA14 / A018C5A0 | A01FC174 / A018EC28 |

The three-byte header contains selector 1, payload length 4 and their XOR.
The following little-endian word packs the previous mode in bits 0–6,
requested mode in 7–13, a flag field in 14–15, an argument in 16–23 and the
XOR of the first three payload bytes in 24–31. Both checks matter. Service
mode 6 is a low nibble of the decoded requested mode (EL71 A0549EC4, S68v31
A01FC204, S68v52 A01FC964). An invalid record yields decoded fields
`{0, 1, 0, 0}`. On the reset path the writer copies the old requested mode
into the previous-mode field, sets the flag field to 1 and takes the new
mode and argument from the caller.

For input mode 1 the selector checks source 3, then 0 or 1, then 2.
Source 3 selects 4. Source 0 or 1 selects 0x12, subject to the battery check.
Otherwise source 2 selects 3 and no active source selects 0. On both S68
builds an unregistered source 0 or 4 defaults to true (v31 A01FAD94,
v52 A01FB4E4). With callbacks registered the key and battery checks are:

| Operation | S68v31 | S68v52 |
|---|---|---|
| Sample KP_IN0 bit 0x200 / low means pressed | A01CBBFC–A01CBC14 / A0171CBC | A01CC49C–A01CC4B4 / A017424C |
| Latch and register source 0 | A0165E74–A0165EA8 | A01682D8–A016830C |
| Register source 4 / battery reading above 3200 | A0165AC4 / A0168178 | A0167F28 / A016A5E0 |

The normal-mode request above computes the same 0x12 as the key branch and
supplies argument zero. Calls at S68v31 A01B51AC and S68v52 A01B78F8 also
supply that pair directly. A mode request does not guarantee a hardware
reset. The state machine can dispatch another transition (S68v31 A01FB9BC,
S68v52 A01FC11C). These are static findings. No seven-byte record was
captured from a normal restart on a physical phone.

### Post-reset key samples (fact 33)

`test/emu/restart_test.py --mode ram`, with the menu key released. Times
are seconds on the emulator trace clock. In both runs the startup scenario
logged one ONLINE activation and deactivation, both before reset.

| Trace | SCU_RST_CON = 0 at 0xF4400014 | Stock KP_IN0 read | PMIC evidence |
|---|---:|---|---|
| `play-restart-el71-ram`, EL71v45 | 126.405490 | 127.361089, PC A05183C4, 0xA300 | 128.110375, POWER 0x0E = 0x14, POWEROFF ([pmic.md](pmic.md) fact 9) |
| `FW89-restart-s68-ram`, S68v52 | 109.900138 | 110.683005, PC A01CC4A8, 0xA300 | no PMIC events in this trace |

The EL71 trace demonstrates a stock switch-off request after a successful
SCU reset. The stock's first PM_WADOG edge alone cannot establish a successful
boot to the user interface. Neither trace measures the physical PMIC window.

### Paired stock restart controls (fact 34)

Two independent copies per board started without a SIM. After
the startup key was released, the debugger stopped at the next PM_WADOG
write. Each pair entered the same stock pre-reset routine, changing only
the SRAM record. KP_IN0 read 0xA300 (END up) after all four resets.

| Stock | Cleared record | Normal request `01 04 05 01 49 00 48` |
|---|---|---|
| EL71v45 | Reset at 7.177 s. Selector input 1, result 0. PMIC POWER 0x14 at 8.860 s, then one watchdog toggle. | Reset at 7.177 s. Selector input and result 0x12. No switch-off request. Regular watchdog service about every 2.20 s through 35.80 s in a repeat run. |
| S68v52 | Reset at 7.176 s. Selector input 1. From 8.280 s the watchdog toggled every 112.5 ms, the switch-off loop. | Reset at 7.176 s. Selector input 0x12, mode and argument `12 00` at A01FC1E4. Regular watchdog service every 2.20 s through 49.01 s. |

The EL71 selector's argument at A8E29990 was read at A0548AB4 and on return
at A0549744. S68v52 decoded the fields at A8D67858 as `00 01 00 00` or
`01 12 01 00`, respectively, with the selector input at A8D67840.
Both normal requests reached the stock insert-SIM screen. A retained image on
the cleared EL71 shows why a screenshot alone cannot prove a successful start.

FW89 uses the cold default 1 as the previous mode, requests normal mode 0x12
with flag 1 and argument zero, and calculates both XOR bytes (fact 32).
EL71 and E71 RAM builds populate both possible slots, S68 RAM builds only 0x80000.
S75 and flash builds retain the cleared slots. The comparison covers EL71v45
and S68v52 in the emulator. S68v31 has the same format by inspection only.
No physical restart result or PMIC watchdog timing is established by this test.

To reproduce the pairs, use a fresh emulator copy of the same stock flash per run. For EL71v45 start
the emulator and wait for `Startup: ONLINE deactivated` in its trace:

```sh
E="python3 tools/emu/emu.py"
$E start rst --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" --sim none --rw \
  --trace-io SCU,GPIO,PMIC --trace-time
$E mon rst "gdbserver tcp:127.0.0.1:23889"
```

Then in `gdb-multiarch`, with zero for both values in the cleared control and the values below in
the other (the eighth byte is zero in both; FW89 itself writes only seven bytes):

```gdb
set architecture arm
target remote 127.0.0.1:23889
tbreak *0xa04d1cac
continue
set {unsigned int}0x80000=0x01050401
set {unsigned int}0x80004=0x00480049
set {unsigned int}0x81000=0x01050401
set {unsigned int}0x81004=0x00480049
set $cpsr=0x600000df
set $lr=0xa0549ebc
set $pc=0xa054875c
tbreak *0xa0548ab4
continue
x/2bx 0xa8e29990
tbreak *0xa0549744
continue
x/2bx 0xa8e29990
detach
```

For S68v52 use `siemens-s68` and its own flash, break first at A018E35C, write only the lower slot,
set LR to A01FC95C and PC to A01FB37C, and break at the selector A01FB554 (input at A8D67840, the
four decoded bytes at A8D67858). After detaching, read SCU_RST_CON, KP_IN0, PMIC POWER and the
intervals of the writes to 0xF4300118 in `build/run/rst/trace.log`; stop the instance with
`python3 tools/emu/emu.py stop rst`.

### Restarts on physical phones

A restart of a cable RAM boot has failed on two physical phones, and the cause is open. From the
FW89 flash image the restart starts FW89 again on EL71, S75 and S68 (emulated).

| Phone | Image | Seen after *Restart* |
|---|---|---|
| EL71v45, SD boot patch and Evgr's 10541, card with a valid `fw89.img` | kit `ce611d9`, cable | Black screen, then a crash sound; possibly a flash LED pulse under a second (uncertain) |
| S68, HWID 404, no SIM | `ce611d92`, cable | Black and silent; the next power-key start ran the stock |

Both consoles ended with `power: restart: SCU reset as the stock's (...)`. `platform/power/sgold2_off.c`
logs that line **before** the console drain, the watchdog hand-over and `hal_scu_reset()`, so it
doesn't show whether the reset happened. Both images predate the normal-mode record (fact 34), and
the EL71's predates the boost guard below. Candidates:

- **The stock chose to switch off.** With the SRAM slots cleared and END up, the cold-start decision
  can return mode 0 (facts 31–34, [charging facts 23–25](charging.md)); the emulated controls
  reproduce it. The normal-mode record addresses this.
- **The PMIC's window** tripped on a stall or an edge around the reset. The emulator can't show it
  (fact 23).
- **What a real RST_CON resets** is unknown (fact 26).

On the EL71 a normal startup can load the card's image before any animation: the MMI handler
A0506E50 calls the startup CSM creator A05C0B3C in normal mode 0x12 (separate paths for charge-only
and RTC), and the SD patch hooks its onCreate slot A083054C to A1400000. So a dark screen doesn't
tell these stages apart. The card boot console uses 115200 baud even after a cable upload at the
kit's 1625000. The cable alone gives no evidence that the ROM entered serial download.

Useful evidence from a phone: the PMIC turn-off reason at the very next start (another power cycle
can change it; bits in [PMIC facts 20–21](pmic.md)) and a passive 115200-baud capture after the
reset. On the EL71 a stock start with the same card but `fw89.img` renamed while off separates
loading that image from the earlier steps, without changing the flash.

**Boost off before the reset (EL71, E71).** The flash and the display share VBOOST ([board facts 49,
52, 63](board-el71.md)). `hal_light_boost_off()` runs before the reset. On the E71 it writes both
PWM levels to zero and switches the PMIC's own step-up off (SUPPLY_ENABLE_2 = 0x09), checked by
reading it back. On the EL71 it disables LED2, allows 20 ms for any lit backlight to drain the
supply, writes both PWM levels to zero and checks LED2 by reading LIGHT_CONTROL ([display facts
34–35](display.md), [PMIC fact 28](pmic.md)). A failed check selects switch-off. This guards the pin
transition; the readback can't establish the capacitor's voltage.

`test/emu/restart_test.py` checks the EL71's light shutdown before the reset, the boot ROM pass and
continued stock PM_WADOG service on an unpatched flash.

## How long FW89 has

| Watchdog | Deadline | Confidence |
|---|---|---|
| SCU | Disable (or serve) within **≈ 2.88 s of the jump**: 3.0 s after reset minus the boot ROM's time. The emulated boot ROM uses 120 ms; on hardware the boot ROM time is unknown ([boot-handover.md](boot-handover.md) open questions). FW89 disables it in its first few hundred instructions, as the stock does. | verified (emulated); hardware margin unknown |
| PMIC, first action | The stock drives the pin 0.34 ms after the jump. When the PMIC's window starts (power-on or first edge), and so how long FW89 could wait, is unknown. FW89 takes the pin as early as the stock: output low, then high, right after the SCU watchdog is off and before the clock and SDRAM set-up. | verified (stock timing); the window start is unknown |
| PMIC, after that | Toggle at least every 2.2 s, at most every 450 ms, guarded by an STM timestamp ("FW89's policy"). | inference from facts 16–21 |

## Sequence

FW89's first steps:

1. IRQ and FIQ stay masked (they are at the jump).
2. SCU watchdog off (fact 6):
   1. WDTCON0 = password access: current value with WDTHPW1 = 0xF, WDTLCK = 0, WDTHPW0 =
      WDTCON1 bits.
   2. WDTCON0 = modify access, ENDINIT = 0.
   3. WDTCON1 = WDTDR.
   4. Password access again.
   5. Modify access, ENDINIT = 1.
   6. Check WDT_SR.DS = 1.
3. PM_WADOG:
   1. GPIO_CLC = 0x108 (GPIO module on).
   2. DSPOUT1 = software-controlled output low, then high.
   3. Store the STM timestamp.
4. Clocks, SDRAM, and so on ([clocks.md](clocks.md), [ebu-sdram.md](ebu-sdram.md)). A busy-wait
   anywhere in early boot (PLL lock, SDRAM busy) has to stay well under the PMIC period, or serve
   the watchdog while waiting.
5. From then on, toggle DSPOUT1 bit 9 at least every 2.2 s, never sooner than 450 ms after the last
   toggle.

**FW89:** `hal/src/boot/wdt.c` does steps 2 and 3 in `hal_boot_early()`, before the
clocks; STM_CLC is set to 1 MHz first so the take-over has a timestamp. `hal_pmic_wdt_poll()`
toggles when 1 s has passed since the last toggle and does nothing before that, so no two toggles
come closer than 1 s. Long loops before the watchdog thread runs poll it (the image check, the wait
for the 32 kHz clock, the bare image's SDRAM test every 64 Ki words).
In the emulator the GPIO trace shows intervals of 1.000–1.007 s (`test/emu/bare_hello.py`).

## FW89's policy

Who serves the PMIC watchdog, and what happens on a hang (D34; `platform/watchdog.h`,
`hal/wdt.h`, `CONFIG_FW89_WATCHDOG`, on in the FW89 configurations):

- **The pin is toggled at the stock's period:** the watchdog thread's check, at deadlines 2.18 s
  apart so that the wake-up's latency keeps the gap within 2.2 s (`hal_pmic_wdt_serve()`: a toggle
  if 450 ms have passed since the last, facts 16–17), and before an SCCU sleep as the stock's
  watchdog client ([clocks.md](clocks.md) fact 30). Until the check's first toggle, during the boot,
  the NuttX tick interrupt polls it (`hal_pmic_wdt_tick()`, a toggle when 1 s has passed); after it
  the tick steps in only 2.19 s after a toggle. That happens when the check came less than 450 ms after
  a sleep's own toggle and had to leave the pin alone (the stock waits the 450 ms out, fact 17), and
  when the check is late, so that the phone stays on for the whole lease and not just the PMIC's 3 s. The
  thread starts after the mounts (`pmb887x_watchdog_start()`): they run above its priority, and the
  repair of a cut reclaim takes seconds. Each erase and write of a mount starts the 30 s again
  (`pmb887x_start_goes_on()`): the first format of a whole drive takes longer.
  Busy-waits with interrupts off poll it too (`hal_pmic_wdt_poll()`, the RTC's 700 ms oscillator
  start, [rtc.md](rtc.md)).
- **It toggles only under a lease.** `hal_pmic_wdt_lease(us)` lets it serve for that long.
  `up_timer_initialize()` gives the start-up 30 s (`WATCHDOG_BOOT_LEASE_MS`). After that the
  **watchdog thread** (priority 220, above every FW89 thread; `pmb887x_power.c`) renews it for 5 s
  (`WATCHDOG_LEASE_MS`) every 2.18 s (`WATCHDOG_CHECK_MS`, the stock's serving period, facts 16–17,
  less the wake-up's latency), but only while every registered client has beaten within its timeout.
  A client that waits for events calls `watchdog_idle()` before the wait (its beat, then idle): the
  check skips it until its next beat, so it need not wake to beat
  ([power-wakeups.md](../power-wakeups.md)).
- **Idle clients:** an idle client still hangs in its wait when a wake-up is lost, an event source
  stops or a producer dies. It gives the watchdog its event source (`watchdog_source()`:
  `pending()`, whether input waits for it, asked without `poll()`: `bus_pending()` and `FIONREAD`,
  because the keys device has one poll slot, the UI's; `ping()`, a wake through that source), and
  the 2.2 s check covers it two ways:
  - **unanswered work:** input seen waiting at a check, with no beat since, for
    `WATCHDOG_EVENT_MS` (10 s): `wdt: <name>: event not handled for <n> ms, switching off`;
  - **liveness ping:** an idle client without a beat for `WATCHDOG_PING_MS` (3 min) gets a ping
    from the check and must beat within the lease (5 s):
    `wdt: <name>: no answer to ping for <n> ms, switching off`.
  Both run in the check's own wake-up, so the producers are untouched and nothing else wakes;
  the ping wakes only a client that has slept 3 min (the UI with the screen dark: 1 wake-up in
  180 s; powerd beats every 5 s and is never pinged). Clients: the UI (keys, bus, wake pipe;
  the ping is `ui_port_wake()`) and powerd (bus, charger pipe; the ping an empty charger record).
  `fw89 wdt-hang event` and `fw89 wdt-hang ping` register an idle client that hangs each way.
- **Clients:** a thread whose hang should end in a switch-off calls
  `watchdog_register(name, timeout_ms)` and `watchdog_beat()` in its loop. Today: the UI thread
  (20 s, `ui/port/port_nuttx.c`) and powerd (10 s).
- **On a hang** the phone writes a full report of it into the EXIT log ([logs.md](../logs.md#crashes))
  and stops as after a panic; the next start copies the report. Three things see one:
  - **the check**, when a client misses its timeout, leaves input unanswered or doesn't answer a ping:
    the report is of the client's thread, with the registers it was stopped at, its calls and, if it
    waits for a lock, that lock's holder (`wdt: <name> missed its heartbeat for <n> ms, switching off`);
  - **the tick**, when the lease ran out because the watchdog's thread didn't run or itself hangs: the
    report is of the thread the tick interrupted, and says what the watchdog's thread does;
  - **an FIQ**, when the tick doesn't come either, because interrupts stay masked or a handler doesn't
    return. GPTU0's timer T0 is started again by every tick; 500 ms after the last one it raises
    service request 5, routed to FIQ, which serves the PMIC under the same lease and, once that ran
    out, reports the thread it interrupted ([interrupts.md](interrupts.md), "FIQ in FW89").
  The report has 10 s of service of its own, once (`hal_pmic_wdt_last_lease()`). Then serving stops for
  good, and the PMIC switches the phone off after its maximum time (≤ 3 s, fact 21): turn-off reason 8
  (TURNOFF_REASON bit 1, 0x02, [pmic.md](pmic.md) fact 20) at the next start, shown by
  `fw89 power-info` and the start log. If EXIT can't be written, and in a RAM boot, there is only the
  `wdt:` line, which the log's thread saves in the time left. A renewal more than half a lease (2.5 s)
  after the one before logs `wdt: lease renewed late, <n> ms after the last (lease 5000 ms)`.
- **What still leaves nothing:** a CPU that stops in a bus access or a sleep that doesn't end; code
  that masks FIQ as well (the flash driver's and the clock's sequences, which are bounded); the
  switch-off's own loop; SDRAM that no longer answers; an FIQ in a RAM boot, whose threads keep it
  masked.
- **Worst case** from a hang to the switch-off: timeout + 2.2 s check + the report (about 1 s, 10 s at
  most) + the PMIC's maximum (≤ 3 s): about 26 s for the UI. Hung in its wait: 10 s + 2.2 s
  check + the same tail with input waiting (about 15 s), or up to 3 min + 5 s + 2.2 s and the
  tail without.
- **Switch-off on purpose** ([pmic.md](pmic.md), "Switching off"): one last toggle and
  `watchdog_shutdown()` before the first step that can wait for a lock, so that the PMIC ends a hang in
  any of them; no report is written then, since the flash takes no more writes. A restart does the same
  before its last steps. Then POWEROFF, then (one toggle if
  450 ms have passed and) toggling every 112.5 ms (fact 18), the stock's fallback that both
  stock firmwares reached at switch-off in the emulator (pmic.md facts 10–14).
- **No lease, no policy:** `os/bare` (HAL tests, bare-metal tools) and the NSH configuration never
  take a lease, so the tick (or the caller's polling) serves unconditionally: NuttX's ostest keeps
  the CPU busy for seconds at a time and would otherwise switch the phone off.
- **Not a reset.** The D1094 switches the phone off; it does not restart it. The user presses END.

Checked in the emulator on the EL71 and the S75 (`test/emu/power_test.py`): intervals 1.000–1.007 s
while the tick serves at the boot; awake after it, the check's 0.58–2.18 s (EL71, `fw89 sleep off`,
60 s), and 0.45–0.92 s while the phone sleeps (`test/emu/sccu_sleep_test.py`, before each sleep);
`fw89 wdt-hang 1000` names the client and the last toggle comes 0.8–0.9 s (trace time) after the
registration. The emulator switches off at the POWEROFF write, so the 112.5 ms loop after it doesn't
run there. What the emulator's PMIC doesn't do: [emu gap](../emu-gaps/2026-12-06-pmic-d1094xx.md).

## Open questions

- The exact PMIC window limits and whether both edges count (facts 21–22). This needs a datasheet
  or a hardware test: for example, toggle at 300 ms and at 2.8 s and read TURNOFF_REASON after the
  reset.
- When the PMIC window starts after power-on, and so how long FW89 may leave the pin untouched.
- What bit 11 of the stock's 0x0D00/0x0F00 GPIO value does. The bsp's 0x0700 (manual, output,
  high, `lib/wdt.c:109`) works on hardware without it.
- Hardware time between reset and the jump, which sets the real SCU watchdog margin.
