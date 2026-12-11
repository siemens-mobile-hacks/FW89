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
- toggles it at a fixed period of about **1 s**, inside the known-good range of 550 ms (bsp) to
  2.2 s (stock);
- never toggles sooner than 450 ms after the last toggle.

The emulator doesn't model the PMIC watchdog, so none of this can be checked there beyond the
GPIO trace. Who serves it and what happens on a hang: "FW89's policy" below.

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
| 18 | The stock also has a path that toggles the pin every 112.5 ms without end (constant 0x1B774). The stock enters it when its switch-off request fails and at the end of a fatal exit; both firmwares reached it at switch-off in the emulator ([pmic.md](pmic.md) facts 10–14). It breaks the minimum window, which suggests that serving too fast is used to make the PMIC switch the phone off on purpose. | el71, s75 | Ghidra /es89/EL71 A04D1ED4; S75 fullflash A01CC23C; stock traces (T3.5b) | from stock code; verified (emulated); the purpose is an inference |
| 19 | The bsp serves the PMIC watchdog every 550 ms (toggle, guarded by elapsed time), validated on hardware. If the pin is not already a software-controlled output, it first sets it to output high; it keeps an existing output level because "changing it here can reset the PMIC". | PMB8876 phones | bsp `lib/wdt.c:91-110, 133-146`; `loaders/flasher89/src/platform.c:7` | verified (bsp, hardware) |
| 20 | One saved PMIC reset dump (D1094EC) has TURNOFF_REASON = 0x08. The source reads it as code 8 (WATCHDOG_MAX_TIME), but the register is a bit mask that the stock decodes 0x08 → 6 "by register" and 0x02 → 8 "watchdog max" ([pmic.md](pmic.md) fact 20), so the dump doesn't show a watchdog turn-off. Whether the register records watchdog turn-offs on real hardware is open. | D1094EC | `new-doc/siemens_community_docs/pmb887x-dev_unit_pmic_PASIC.md`, reset dump table (register 0x05); pmic.md fact 20 | verified (hardware dump: value); meaning corrected from stock code |
| 21 | Window: the minimum lies at or below 450 ms (stock never goes below it; bsp 550 ms works). The maximum lies at or above 2.2 s (stock period) and is probably 3 s (WDT_TIME = "3S"). The exact limits are not known. | el71, s75 | facts 11, 16, 17, 19 | inference |
| 22 | The stock toggles every 2.2 s, so the same edge direction comes back only every 4.4 s, which is longer than a 3 s maximum. If WDT_TIME = 3 s is right, then the PMIC counts both edges. | el71, s75 | facts 11, 16 | inference |
| 23 | The PMIC watchdog isn't modelled in the emulator: a wrong period or a missing toggle doesn't reset the emulated phone. | — | [../emu-gaps/README.md](../emu-gaps/README.md) "Known before work started" (T0.2 writes it up) | verified |

## Facts: the stock's restart (SCU reset)

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 24 | **The stock restarts with a hardware reset through the SCU, not a watchdog.** Its reset routine (A07FD690, reached through A0549EBC with r0 = 0): IRQ/FIQ masked (A07FCA28); ENDINIT cleared by a password access and a modify access of WDTCON0 with ENDINIT = 0 (A07FD6D0, the fact 4 sequence); `SCU_BOOT_FLAG` (0xF4400078) = 0; `SCU_RST_CON` (0xF4400014) = 0, i.e. SWBOOT = 0, the boot configuration from the pins; then ENDINIT set again (reached only if the reset didn't happen). A0018434 writes the same two registers, clearing ENDINIT first only if it is set. | el71 | Ghidra /es89/EL71 A07FD690–A07FD6C8, A07FD6D0–A07FD71C, A0018434–A0018458; register names: bsp `lib/gen/pmb8876_regs.h` (SCU + 0x14 RST_CON, + 0x78 BOOT_FLAG) | from stock code |
| 25 | Its callers: A04D2794 stores a reason record, runs A0548770 and A054875C (the stock's own drivers stopped; A0548770 ends in A07FE4E0, which clears bit 0 of a value read by A07FD250 and written back by A07FD25C, not looked into) and then the reset; A04D2794 is called by the stock's fatal exit (A04D22B4) and by A0549404. | el71 | Ghidra /es89/EL71 | from stock code |
| 26 | The emulator takes a write of SCU_RST_CON while ENDINIT is clear as a hardware reset (`qemu_system_reset_request`, the next RST_SR with HDRST); the boot ROM and the bootcore then start the flash's firmware again. FW89's `hal_scu_reset()` (`hal/src/boot/wdt.c`) does fact 24's register writes; instead of the stock's driver stops it stops PCM and the DSP and turns the backlight off (`power_restart()`), after the files are synced. Whether a hardware reset leaves the external flash and the PMIC as the emulator does is not verified on hardware. | el71 | pmb887x-emu `qemu/hw/arm/pmb887x/scu.c` (SCU_RST_CON write); `test/emu/power_menu_test.py` (FW89 starts again after *Restart*) | verified (emulated) |

## How long FW89 has

| Watchdog | Deadline | Confidence |
|---|---|---|
| SCU | Disable (or serve) within **≈ 2.88 s of the jump**: 3.0 s after reset minus the boot ROM's time. The emulated boot ROM uses 120 ms; on hardware the boot ROM time is unknown ([boot-handover.md](boot-handover.md) open questions). FW89 disables it in its first few hundred instructions, as the stock does. | verified (emulated); hardware margin unknown |
| PMIC, first action | The stock drives the pin 0.34 ms after the jump. When the PMIC's window starts (power-on or first edge), and so how long FW89 could wait, is unknown. FW89 takes the pin as early as the stock: output low, then high, right after the SCU watchdog is off and before the clock and SDRAM set-up. | verified (stock timing); the window start is unknown |
| PMIC, after that | Toggle at least every 2.2 s, at most every 450 ms. Proposed: every 1 s, from a timer, guarded by an STM timestamp so that no two toggles come less than 450 ms apart (for example after a missed tick or a manual serve). | inference from facts 16–21 |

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
5. From then on, toggle DSPOUT1 bit 9 about every 1 s, never sooner than 450 ms after the last
   toggle.

**FW89 (T1.3):** `hal/src/boot/wdt.c` does steps 2 and 3 in `hal_boot_early()`, before the
clocks; STM_CLC is set to 1 MHz first so the take-over has a timestamp. `hal_pmic_wdt_poll()`
toggles when 1 s has passed since the last toggle and does nothing before that, so no two toggles
come closer than 1 s; callers poll it at least every 1.2 s (the SDRAM test every 64 Ki words).
In the emulator the GPIO trace shows intervals of 1.000–1.007 s on both phones
(`test/emu/bare_hello.py`).

## FW89's policy

Who serves the PMIC watchdog, and what happens on a hang (T3.5; `platform/watchdog.h`,
`hal/wdt.h`, `CONFIG_FW89_WATCHDOG`, on in the FW89 configurations):

- **The pin is toggled from one place:** `hal_pmic_wdt_poll()`, from the NuttX tick interrupt
  (every 10 ms; a toggle when 1 s has passed). Busy-waits with interrupts off poll it too (the RTC's
  700 ms oscillator start, [rtc.md](rtc.md)).
- **It toggles only under a lease.** `hal_pmic_wdt_lease(us)` lets it serve for that long.
  `up_timer_initialize()` gives the start-up 30 s (`WATCHDOG_BOOT_LEASE_MS`). After that the
  **watchdog thread** (priority 220, above every FW89 thread; `pmb887x_power.c`) renews it for
  2 s (`WATCHDOG_LEASE_MS`) every 500 ms (`WATCHDOG_CHECK_MS`), but only while every registered
  client has beaten within its timeout.
- **Clients:** a thread whose hang should end in a switch-off calls
  `watchdog_register(name, timeout_ms)` and `watchdog_beat()` in its loop. v1: the UI thread
  (20 s, `ui/port/port_nuttx.c`); powerd and the other services register when they exist.
- **On a hang:** when a client misses its timeout, the watchdog thread first logs
  `wdt: <name> missed its heartbeat for <n> ms, switching off`, then stops serving for good
  (`hal_pmic_wdt_stop()`). The tick stops toggling, and the PMIC switches the phone off after its
  maximum time (≤ 3 s, fact 21): turn-off reason 8 (TURNOFF_REASON bit 1, 0x02, [pmic.md](pmic.md) fact 20) at the next start, shown by `fw89 power-info`
  and the start log. If the watchdog thread itself can't run (a higher-priority thread or the
  kernel stuck, interrupts off for good), the lease runs out and the same happens without the log
  line ("wdt: lease ran out" if it runs late). A renewal more than half a lease (1 s) after the
  one before logs `wdt: lease renewed late, <n> ms after the last (lease 2000 ms)`: the warning
  a starved watchdog thread gives before a longer stall switches the phone off silently.
- **Worst case** from a hang to the switch-off: timeout + 0.5 s check + 2 s lease + 1 s period +
  the PMIC's maximum (≤ 3 s): about 27 s for the UI.
- **Switch-off on purpose** ([pmic.md](pmic.md), "Switching off"): POWEROFF, then (one toggle if
  450 ms have passed and) toggling every 112.5 ms (fact 18), the stock's fallback that both
  stock firmwares reached at switch-off in the emulator (pmic.md facts 10–14).
- **No lease, no policy:** `os/bare` (HAL tests, bare-metal tools) and the NSH configuration never
  take a lease, so the tick (or the caller's polling) serves unconditionally: NuttX's ostest keeps
  the CPU busy for seconds at a time and would otherwise switch the phone off.
- **Not a reset.** The D1094 switches the phone off; it does not restart it. The user presses END.

Checked in the emulator on both phones (`test/emu/power_test.py`): intervals 1.000–1.010 s while
served; `fw89 wdt-hang 1000` names the client and the last toggle comes 0.8–0.9 s (trace time) after
the registration; after the switch-off request the toggles come every 112.5 ms. The emulator doesn't
switch off in either case ([../emu-gaps/2026-12-06-pmic-d1094xx.md](../emu-gaps/2026-12-06-pmic-d1094xx.md)).

## Open questions

- The exact PMIC window limits and whether both edges count (facts 21–22). This needs a datasheet
  or a hardware test: for example, toggle at 300 ms and at 2.8 s and read TURNOFF_REASON after the
  reset.
- When the PMIC window starts after power-on, and so how long FW89 may leave the pin untouched.
- What bit 11 of the stock's 0x0D00/0x0F00 GPIO value does. The bsp's 0x0700 (manual, output,
  high, `lib/wdt.c:109`) works on hardware without it.
- Hardware time between reset and the jump, which sets the real SCU watchdog margin.
