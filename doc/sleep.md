<!-- SPDX-License-Identifier: MIT -->
# CPU clock governor and deep sleep

How FW89 picks the CPU's clock while it runs and while it waits, and how it stops the clocks
between paging blocks. The hardware and the stock's sequences are in
[hw/clocks.md](hw/clocks.md) (its facts are cited here as "fact N"); what wakes an idle phone is in
[power-wakeups.md](power-wakeups.md). The interface is `platform/include/platform/cpu.h`, the code
`platform/cpu`, `hal/src/boot/clock.c` and `hal/src/sccu`. Decisions: D65, D70, D86.

| State | Clocks | When |
|---|---|---|
| Running | 208 MHz, or the user's cap | any thread or handler runs |
| Idle at 208, 104 or 52 MHz | the CPU divider alone | the idle thread waits and a client asked for that level |
| Idle at 6.5 MHz | AHB and EBU on the 26 MHz oscillator, SDRAM in self-refresh | the idle thread waits, no request, no DMA |
| SCCU sleep | oscillator and PLL off, CPU and GSM timer stopped | as above, and the next event is more than 8 TDMA frames away |

The SGOLD boards have the CPU divider only (26, 52, 104 MHz, and 208 MHz with the screen lit,
[hw/sgold-s66-clocks.md](hw/sgold-s66-clocks.md)) and a deep sleep of their own way in and out,
[below](#the-sgold-phones).

## The running clock and its cap

All SGOLD2 phones run at 208 MHz: `hal_boot_early()` ends there, with the stock EL71's mode
(facts 8, 9; the register steps are in [hw/clocks.md](hw/clocks.md) "Sequence"). fSYS, FPI1 and
AHB_PER stay at 52 MHz and the EBU at 104 MHz, so no peripheral clock, baud rate or flash timing
depends on the running clock, and time follows the STM (D47). The stock S75 and S68 never select
208 MHz (facts 10, 21, 22); FW89 runs them at it all the same.

The user can cap it: Settings > Processor offers 208 MHz (default), 104 MHz and "52 MHz (best
effort)", kept as `cpu_max_mhz` in the UI's "system" settings (`FW89_SYS_CPU_MAX_MHZ`) and applied
when the UI starts. The SGOLD phones have the same default and offer 26 MHz too;
while their screen is dark a 208 MHz cap runs at 104, because they can't sleep deeply at 208
([below](#the-sgold-phones)). Only a playing video keeps 208. Their RAM boot starts at 104 MHz.
`fw89 cpu max [208|104|52|26]` (26 on SGOLD only) sets it until the next start. The switches
themselves are in [hw/clocks.md](hw/clocks.md#the-running-clocks-cap).

Two clients lift the running clock to 104 MHz through a 52 MHz cap; every other request concerns
the waits only:

- **`CPU_CLIENT_SIM`:** from the start of each ATR and APDU to its end (`cpu-info: clock cap=52
  run=104`). hal/src/sim also takes every received byte in the module's interrupt into a 512-byte
  ring (the stock's IMSC = ERR | OK, gsm-l1-calibration.md facts 12, 15), so a reader that is held
  off loses nothing. Polling the bytes, one every 118 µs, doesn't survive a preemption: the stack
  then resets the card.
- **`CPU_CLIENT_RADIO`:** as long as a dedicated or packet channel is open. The scan and the camp
  stay at the cap.

**What a cap costs** (emulator, EL71 image; the share of a sample's length that `fw89 decode
FILE --time` takes for assets/samples):

| Decoder (sample) | 208 MHz | 104 MHz | 52 MHz |
|---|---|---|---|
| pvmp3 (01-morning-waltz.mp3) | 9.7 % | 19.6–19.9 % | 40.4 % |
| pvaac (02-sunrise-parade.m4a) | 11.2 % | 22.6–22.8 % | 57.2 % |
| tremor (06-blue-hour.ogg) | 13.0 % | 32.0–32.2 % | 51.7 % |
| opencore-amrnb (05-night-bells.amr) | 4.6 % | 7.7–7.8 % | 15.1 % |
| flac-dsp (03-spring-sea.flac) | 4.8 % | 5.4–6.5 % | 7.6 % |

At 104 MHz registration, GPRS and calls work as at 208, and Java runs at half the speed (the EL71's
debug VM needs about 80 % of 208 MHz for a 100 ms tick MIDlet). At 52 MHz GPRS takes twice as long,
and in the emulator GPRS after a call fails on the EL71, S75 and S68: it is not proven at that cap.
Boots at 104 and at 52 MHz bring the SIM up once and register (8 of 8 on each of the three boards).

## The idle levels

NuttX's `up_idle()` masks IRQ and calls `cpu_idle()`, which waits through `hal_clock_wait()` at the
lowest level allowed. The levels are the stock's (facts 13, 14, 16).

- **Back at the running clock before any handler.** IRQ and FIQ stay masked across the wait, the
  clock and SDRAM are restored, and the interrupt is taken after `up_idle()` unmasks. No handler
  ever runs slower than the running clock, and nothing is restored in the IRQ entry.
- **No peripheral clock changes** ([hw/clocks.md](hw/clocks.md) "Clock dependencies").
- **A running DMA channel forbids self-refresh:** the 6.5 MHz level falls back to 52 MHz while
  DMAC_EN_CHAN shows one, checked in the HAL with IRQ masked.
- **Requests:** a client asks for a minimum idle level (`cpu_request()`); the highest wins, never
  above the running clock. The policy keeps the resulting level, so the idle path reads one byte.
- NuttX's own PM framework (`CONFIG_PM`) is not used: it decides over seconds, the stock at every
  idle entry.

| Client | Request | While |
|---|---|---|
| audio | 52 MHz | the DSP (or the SGOLD's output) plays |
| java | 52 MHz | a suite runs and is shown; a minimized run holds nothing (`fw89_java_shown`), and the MIDlet sees no change. A call or the switcher in front is not minimized |
| video | 208 MHz | a video plays, so a frame's decode never starts with a switch up; dropped at pause, the end and close |
| camera | 52 MHz | the camera interface writes SDRAM on its own |
| l1 | a higher level | the scan, the synchronisation and a dedicated or packet channel; **nothing while camped** |
| radio, sim | 104 MHz | as above: these also lift the running clock |

The UI holds nothing: its timers wake the CPU at full speed, and the display's DMA is covered by
the DMA rule. A floor changes only the waits, never the speed code runs at. JBenchmark on the
emulated S75 scores the same with the governor on and off.

`fw89 governor on|off` switches the governor at run time (on at boot); off, the idle thread waits
at the running clock. `fw89 cpu-info [reset]` prints the time and waits per level, the switches and
their worst times, the requests, the cap and the real clocks from the CGU registers
(`cpu-info: clock cap=104 run=104 cpu_mhz=104 ahb_mhz=104 fpi1_mhz=52`).

## The SCCU sleep

The stock's deepest idle state (facts 27–50), on at boot. This part describes the SGOLD2 phones. `fw89 sleep off`
turns it off until the next start. A phone that turns off by itself with the screen off (the PMIC
watchdog) would be a sign to do that.

**When.** The idle thread sleeps when all of this holds, with the screen on or off:

- the policy allows the 6.5 MHz level and no DMA channel runs;
- no veto: `fw89 sleep off`, a UART peer on the connector (`accessory_uart_peer()`: the stock
  doesn't sleep with a data cable, a USB cable or a boot box either, fact 48; FW89 adds any unknown
  accessory that holds AC_RX high), or USB, which needs the PLL even while it waits for a bus reset;
- the console UART is idle (`platform_console_busy()`): nothing left to send, nothing received for two
  seconds. A PC's AT or OBEX dialogue rules the sleep out for its whole length
  ([obex.md](obex.md#one-port-three-users));
- the 32 kHz reference has been measured (facts 27, 28, 41);
- the Bluetooth controller is asleep or off ([hw/bluetooth.md](hw/bluetooth.md#controller-sleep));
- every client leaves more than 8 frames (`HAL_SCCU_MIN_FRAMES`).

**The clients** are the stock's three (fact 30):

| Client | Limit |
|---|---|
| PMIC watchdog | toggled right before the sleep if 450 ms have passed since the last toggle; no sleep goes past 2.2 s after it (`hal_pmic_wdt_sleep_us()`) |
| OS | two TDMA frames (9.23 ms) before the first OS timer (`hal_os_sleep_budget_us()`) |
| Layer 1 | camped, the frames to its next scheduled receive, less 2 (`gsm_l1_sleep_frames()`); without a job, 457; nothing while it has a scan, a synchronisation, a dedicated or a packet channel |

FW89 adds one limit the stock doesn't have: the watchdog policy's 5 s lease
([hw/watchdog.md](hw/watchdog.md), "FW89's policy"). A lease that runs out stops the serving for
good and its renewal runs only after the wake-up, so a sleep ends 200 ms before it would run out
(`HAL_PMIC_WDT_LEASE_MARGIN_US`).

**How.** `hal_sccu_sleep(frames)` runs the stock's routine (facts 31, 33) from SRAM with its values.
As in the stock it is aligned to the frame: layer 1's mid-frame interrupt off, one 6.5 MHz wait, and
the sleep only if that wait ended on the frame interrupt, which is consumed. Every client is told
the frames slept plus that frame. The one-time set-up is the stock's per phone (facts 34, 42).

- **No data memory while SDRAM refreshes itself:** both this routine and the 6.5 MHz wait keep all they
  need in registers. A variable in SRAM isn't safe there: SRAM is mapped write-back like SDRAM, the S75
  and the S68 leave the D-cache on across the sleep as their stock does (fact 31), and the line a load
  brings in can push a changed line of SDRAM out to a chip that is asleep. The EL71 turns the cache off
  first. The same goes for a TLB miss: the page tables that map the routine and the registers are in
  SRAM ([architecture.md](architecture.md), "Memory map at run time"). What was under way before is
  finished by then: the write buffer, through which a line pushed out goes too, is drained last, and
  the read of SDRMREF that follows takes its turn behind any line still being filled. The stock's S75
  does no more: it drains and sets SELFREN, with a changed D-cache kept across the sleep, and so do all
  phones at each 6.5 MHz wait (clocks.md facts 13 and 31). The emulator has neither a data cache nor a sleeping SDRAM
  ([emu-gaps](emu-gaps/2026-12-10-sdram-self-refresh.md)), so `tools/check_sleep_code.py` checks the
  linked code of every build.
- **A wait that finds no end:** the stock's routine waits without a limit for the SDRAM controller, the
  clocks and the PLL. FW89 gives each about a second; then the step's number goes into the RTC's mark
  (`enum hal_sccu_step`), the PMIC switches the phone off, and the next start says which it was
  ([logs.md](logs.md#crashes)).
- **The tick** (GPTU0) is paused across the sleep; afterwards the missed ticks run and the timers
  that are due expire, as the stock adds the frames to its tick count.
- **The time:** the sleep measures the real time from the GSM timer (the frames slept plus the TPU
  counter's difference, fact 43) and adds to `hal/stm.h`'s time only what the STM didn't count. That
  is right whether the STM stops with the oscillator (as the stock assumes and the emulator does,
  fact 44) or not.
- **The frame timing:** a sleep's length comes from the 32 kHz clock, so the phone's frame grid
  drifts from the cell's (fact 46). Layer 1 corrects it as the stock does, once per paging period
  from the block it reads (fact 47): `gsm_l1_slept()` counts the skipped frames towards the timing
  tracker's and the AFC loop's updates. Without it every own paging block fails after about 840
  sleeps.
- **The radio between two blocks,** the sleep or not, as the stock's (gsm-l1-dsp.md facts 67 and 69,
  gsm-l1-rf.md fact 56): with the block read, the receiver's supply goes off (PM_RF2_EN, EL71 and S75)
  and the DSP gets BB_OFF, then IDLE, the latter not while sound plays. The neighbours are measured at
  every other wake-up, at each one while the serving cell's level varies. The supply comes back three
  frames before the next block, the transceiver is set up in the next one, and a request that comes in
  between waits for that.
- **Paging and BCCH blocks end early,** as the stock's: after the first and the second burst layer 1
  asks the DSP whether it has decoded the block, and leaves the other bursts to the air
  (gsm-l1-dsp.md fact 61).
- The paging plan also holds with AGCH-reserved blocks (BS_AG_BLKS_RES ≠ 0) and in limited service.

Not built into RAM-booted images (`CPU_SCCU_SLEEP`): the EL71's SRAM has no room for the
routine, and a RAM boot comes over a cable or the boot box, with which there is no sleep anyway.

### Without a cell

GSM is on and layer 1 has no job: between two searches ([gsm.md](gsm.md)), without a SIM, while the SIM
waits for its PIN, and whenever else nothing is camped. The phone then sleeps as the stock's does
([hw/clocks.md](hw/clocks.md) fact 52).

- **Entry.** Nine frames without a request after a job: the receiver's supply goes off (EL71, S75; the
  S68 and E71 keep it), the DSP gets BB_OFF, then IDLE unless sound plays. Only when both commands
  are done does layer 1 offer its 457 frames. So nothing sleeps over a running receiver or DSP job.
- **Length.** The OS timers and the PMIC watchdog, as with GSM off.
- **Exit.** A request (the next search, a search for networks by hand, a reset) ends the rest: the receiver on,
  two frames, the transceiver's initialisation, also on the phones whose supply stays on, then the
  request. The search's timer is an OS timer, so the sleep before it ends in time.
- **During a search** there is no sleep, as on the stock. While the SIM waits for its PIN there is no
  search either: the stock looks for a cell for emergency calls, which FW89 doesn't allow then
  ([gsm.md](gsm.md)).

### With layer 1 off

The stock has no counterpart. When layer 1 releases the TPU, platform/cpu runs the TPU's frame
counter in its place, with no frame program and no RF, because the sleep's entry and exit need the
frame interrupt (facts 29, 33). RF set-up reserves the TPU before it initialises the transceiver
(`cpu_sleep_radio()`), and as long as layer 1 runs only layer 1 may offer frames.

- **Length:** the OS's next timer and the PMIC watchdog, at most 476 frames (2.2 s). Longer sleeps
  would need the PMIC watchdog's period changed, which the stock never does (watchdog.md fact 12),
  or the watchdog off, which the hang protection forbids.
- **Wake sources:** the OS timer, the watchdog, keys (HWWAKEUP KPD_EN), the RTC (RTC_EN, with the
  RTC interrupt enabled too, fact 50), the SIM (SIM_EN), and the charger and accessory interrupts
  (bit 16, on the S75 EXT_EN).
- **The 32 kHz reference** is measured again every 15 minutes and when the board temperature moved
  more than 5 °C (powerd passes it every 5 s, `cpu_sleep_temperature()`; its first sample enables
  this mode).
- **The clock:** after a new valid reference, every 2 minutes, and after sleeps of at least 1 s, the
  next idle pass reads the RTC's CNT and T14 and corrects CLOCK_REALTIME only. The SGOLD2 RTC has no
  documented trim, so software accumulates the crystal's error from REFOUT between samples (facts
  41, 46); setting the time resets it.

### Differences from the stock

- In a wake-up that measures, the stock receives the neighbours in the block's own frames, FW89 in the
  three frames after it. FW89's receiver is on two to three frames longer then.
- The stock's screen stays lit at the PIN question, and on the EL71 without a SIM: it doesn't sleep there.
  FW89's goes dark, and it sleeps.
- FW89's DSP has decoded a block after two bursts, the stock's after one: at the same moment of the
  frame its status word still says busy. The cause is in FW89's receive path (gsm-l1.md fact 27) and
  isn't known; the DSP in IDLE before the block and CCH_RX sent a frame earlier, as the stock does,
  don't change it in the emulator.
- The watchdog's lease, above, and the images' CPU-load count (`CONFIG_SCHED_CPULOAD_EXTCLK`,
  fed from the tick interrupt), which counts a sleep as idle time.
- The E71 is built like the EL71 (D-cache steps, HWWAKEUP), but its stock was not traced.

### The SGOLD phones

The same code decides and keeps the time (`platform/cpu/cpu.c`); the way in and out is the phone's own
([hw/sgold-sleep.md](hw/sgold-sleep.md), its facts are "sleep fact N" here), in
`hal/src/sccu/sccu_sgold.c`. The board data names the order of the stock's steps, A, B or C; on B and C
the RF strap selects a second variant, as in the stocks. The routine is copied to the ITCM before the first
sleep and runs there: the second variant stops the bus.

FW89 sleeps from 16 frames on, as the stocks. It stays awake while one of these holds, counted by name in
`fw89 power-info` (`awake for`) and in the power summary:

| Name | Reason | From |
|---|---|---|
| `dsp` | the DSP's clock is on: sound, a recording, layer 1 | sleep fact 4, read from CGU_CON2 |
| `charge` | GPTU1 runs: the charging tick | sleep fact 4 |
| `208mhz` | the bus runs on the PLL's second output: the screen is lit and the cap 208 MHz | sleep fact 4 |
| `flash`, `card` | an operation of the flash or the card runs | FW89 |
| `motor`, `keys` | the motor turns, the keypad is lit | FW89 |

A cable, a charger, USB and the console keep it awake as on the SGOLD2, a search for a cell and a call too,
and an accessory that is still being told apart. A headset doesn't.

With Bluetooth on, the phone sleeps while the BlueMoon does, by the stocks' own commands and wake-up lines
([hw/bluetooth-stock.md](hw/bluetooth-stock.md#bluemoon-sleep)): between links, and with a link that has gone
into sniff mode after 5 quiet seconds. A search, a transfer and sound keep both awake. The log has
`bt: controller asleep, usart1 stopped` at the first sleep of a start, `bt: controller refused its sleep` or
`bt: no answer to a sleep command` if a real controller answers otherwise (the phone then stays awake), and at
the switch-off `bt: controller slept=… called=… missed=… woken=… retries=… refusals=…`.

A card nobody uses doesn't: between two accesses nothing runs on the bridge, and 5 s after the last the
card is switched off (`platform/sd`) and identified again at the next. `platform.test_sd_s66` checks that
the driver never waits inside an access without the `card` reason. No emulated SGOLD phone has a card slot
([emu-gaps/2026-12-13-s66-mmc.md](emu-gaps/2026-12-13-s66-mmc.md)), so a phone with a card has to show
that it comes back after a night: the log then has no `sd: the card is gone` line.

**No phone has run this yet**, so FW89 watches it:

- The first sleep of each start is logged with the routine: `sleep: first deep sleep, order C2, …`.
- An abandoned sleep gets a line, `sleep: … went wrong: the CPU's clock did not stop`. The next one is tried.
- A wake-up that kept the CPU busy for more than 30 ms, or a sleep longer than asked, gets
  `… it woke late …, no more until the next start`, and there is none until then.
- A routine that waits for a clock for a second stops there and leaves its step in the RTC's mark, and the
  PMIC switches the phone off. The start after it logs the step ([logs.md](logs.md)) and
  `sleep: … no deep sleep until the next start: the last one did not end`. The start after that tries once
  more. After the second such run powerd forbids the sleep for as long as this build is installed
  (`powerd: no deep sleep with this build: it hung in 2 runs`), kept where `/data` can be written.

`fw89 power-info` has the sleeps, the frames, the failed and the late ones, the longest time awake in one and
whether FW89 stopped sleeping. The image has no such command: there the power summary has the same
counts.

Between paging blocks layer 1 gives its frames through `cpu_sleep_client()`, as on the SGOLD2. The DSP's clock
is off by then ([hw/sgold-s66-dsp.md](hw/sgold-s66-dsp.md#the-dsps-clock)): the `dsp` reason refuses the sleep
otherwise. After the sleep the frames up to the block are the stocks', and one more: two frames after the
frame interrupt that ends the sleep the stocks give the DSP the block's command, FW89 three, on the SGOLD2 too.

### Counters

`fw89 sleep` prints: on or off, the vetoes, `client` (layer 1 gives frames), `timer` (the TPU runs
without layer 1), the reference's state and `rtc_syncs`; the sleeps, `early` (ended by another
interrupt), `abandoned` (the CPU clock didn't stop), `missed` (the wait before it didn't end on the
frame interrupt), the longest, the time asleep, `stm_lost_ms`, and the refused sleeps by reason
(`short_os`, `short_wdt`, `short_bt`, `short_uart`) with the timers that caused most of them; then layer 1's blocks
(decoded, bad CRC, lost), timing moves, the blocks decoded after one and two bursts (`early1`,
`early2`), the wake-ups that measured neighbours (`rounds`), and how often and for how many frames the
receiver's supply was off (`rf_off`, `rf_off_frames`). `fw89 cpu-info` has a `level=sccu` line.
powerd logs an hourly summary ([powerd.md](powerd.md#power-summary)).

## Tests and results

| Test | Checks |
|---|---|
| HAL suites `clock` and `sim` | every level, the restore before the handler, SDRAM's contents, the caps |
| `test/emu/cpu_test.py` | idle residency, governor off and on, audiod's request without underruns |
| `test/emu/java_hidden_test.py` | javad's request goes while a MIDlet is minimized and comes back |
| `test/emu/sccu_sleep_test.py` (`sccu-sleep`; `--soak-ms` for longer runs) | the stock's sleeps traced, then FW89's camped, screen on and off |
| `test/emu/sccu_off_test.py` | GSM off: sleeps, watchdog gaps, time, key and charger wake, then GSM again through DRX |
| `test/emu/sccu_nocell_test.py` (`sccu-nocell`; `--sim none|pin`) | GSM on, no cell: the pauses' length and the share asleep, no sleep with the receiver on, watchdog gaps, time, key wake; then a cell in reach is found by the next search |
| `test/emu/sgold_sleep_test.py` (`sgold-sleep`) | the S66, S65 and C75, and the C75 with the other RF strap, without a network: the routine's steps, the share asleep, watchdog gaps, time, key and charger wake; none with the keypad lit, a charger, a sound or a cable; a sleep that hangs is the last one |
| `platform.test_cpu_sgold_*` (host) | every reason to stay awake; what stops the sleeping |
| `test/emu/sccu_nocell_events_test.py` (`sccu-nocell-events`) | the same rest ended by the charger, USB, SIM traffic, a call without a cell, a manual search, GSM off and on, the clock set back, a Bluetooth link, a tone, the alarm (within 0.5 s of its time, by the RTC's own writes): each served at once, then asleep again; the tone without a gap through a search |

`sccu_sleep_test.py`, no data cable, stock 120 s, FW89 300 s with the screen on and 600 s off:

| | EL71 | S75 | S68 |
|---|---|---|---|
| stock: sleeps, median frames asked, oscillator off | 184, 95, 64.3 % | 267, 95, 91.2 % | 267, 95, 89.9 % |
| FW89, screen on / off: SCCU residency | 89 / 89 % | 89 / 89 % | 89 / 90 % |
| FW89, screen off: sleeps / paging periods | 1567 / 1279 | 1567 / 1276 | 1574 / 1284 |
| FW89, on / off: own blocks decoded; bad CRC, lost | 648 / 1283; 0, 0 | 651 / 1279; 0, 0 | 650 / 1285; 0, 0 |
| FW89, on / off: abandoned sleeps | 0 / 0 | 0 / 0 | 0 / 0 |
| FW89, screen on: PM_RF2_EN low | 94.5 % | 94.5 % | never |
| FW89: PMIC watchdog gaps (emulator's window 0.372–2.954 s) | 0.45–0.93 s | 0.45–0.94 s | 0.45–0.91 s |
| FW89, screen off: blocks ended after 1 / 2 bursts | 11 / 1292 | 14 / 1285 | 14 / 1292 |

The clock stays within 1 s of the RTC. The stock EL71's lower figure is its two long awake
stretches (fact 38). About one sleep in five ends at an OS timer (the watchdog's check, powerd's
battery reading), as the stock's own timers would. In 30-minute runs (3825 paging periods) every
own paging block decoded on all three phones. With the sleep off the watchdog's toggles are
0.58–2.18 s apart.

The SGOLD phones, no cable, screen off, camped on the emulator's built-in cell and attached to GPRS, from 75 s
after the start on:

| | S66 | C75 |
|---|---|---|
| stock: asleep, median frames, over | 89.8 %, 95, 45 s | 89.7 %, 95, 45 s |
| FW89: the same | 71.0 %, 36, 75 s | 78.9 %, 48, 75 s |

FW89's sleeps are shorter because powerd's and the UI's half-second loops cut into them, and each such wake-up
costs about eight frames. The stocks sleep from 12 s after the start on, FW89 only once the network's READY
timer has run out (44 s after the last packet): until then the shared stack reads every paging block, on the
SGOLD2 too. A message whose page came during such a sleep arrived (S66, Osmocom network).

With the radio off, the stocks camped, so the shares don't compare the same work:

| | S66 (order A) | S65 (B) | C75 (C) | C75, other RF strap (C2) |
|---|---|---|---|---|
| stock: asleep, median frames, over | 70.4 %, 50, 175 s | 83.5 %, 95, 314 s | 84.8 %, 95, 344 s | not traced |
| FW89: asleep in the first minute | 75.5 % | 75.2 % | 87.3 % | 86.9 % |
| FW89: asleep over about five minutes | 81.5 % | 81.5 % | 90.4 % | 89.7 % |
| FW89: abandoned, late sleeps | 0, 0 | 0, 0 | 0, 0 | 0, 0 |
| FW89: PMIC watchdog, longest gap | 1.03 s | 1.03 s | 1.02 s | 1.02 s |

In the first minute the S66 and S65 still look for a card. After it powerd's and the UI's half-second loops
end the sleeps, 104 frames at the longest.

The emulator models neither current nor SDRAM self-refresh
([emu-gaps/2026-12-10-sdram-self-refresh.md](emu-gaps/2026-12-10-sdram-self-refresh.md)), and it runs
the same number of instructions per second at every clock.

## Open

- About one 6.5 MHz wait per sleep ends on another interrupt than the frame's (`missed`), so the
  sleep starts a frame later. Which interrupt isn't traced.
- About one sleep in 3500 is abandoned; the blocks around it decode.
- Everything about current, and the points below, is unverified on a phone.

### Hardware check: the governor

1. Charge the phone full, take the charger off and let it rest for 15 minutes.
2. Boot the image, no SIM needed. Close the kit's terminal session except for the console.
3. `fw89 governor off`, then `fw89 powerd status`: note `mv=` and `percent=`. Leave the phone on the
   home screen until `screen=off`, then untouched for **2 hours**.
4. `fw89 powerd status` again, and `fw89 cpu-info` (with the governor off, `switches=0`).
5. Recharge full, rest 15 minutes, boot again, and repeat 3–4 with `fw89 governor on`.
6. Compare the two drops. Doing "on" first one day and "off" first the next cancels the battery's
   own drift.

Expect a smaller drop with the governor on; its size isn't known. A difference below 10 mV or one
percent over 2 h is within the gauge's noise; then run 4 hours. A hang or a reset during step 5, or
wrong colours or garbage when the screen lights again, points at the self-refresh or the EBU switch:
keep the console log. Only hardware can also show the real switch times (cpu-info's
`worst_down_us`/`worst_up_us`) and the S75 and S68 at 6.5 MHz from 208 MHz (their stock switches from
104 MHz).

### Hardware check: current

An ammeter in series with the battery's + terminal (or a bench supply at 3.8 V on the battery
contacts), averaging over at least 60 s; the stock, and FW89 with `fw89 sleep off` and on:

1. SIM in, on the network, no cable, no headset, no card activity. Boot, wait for the idle screen
   and registration, then 2 minutes more.
2. Screen on: the average over 60 s while the backlight is on.
3. Screen off: wait 30 s, then the average over 5 minutes.
4. FW89: plug the data cable and note `fw89 sleep` and `fw89 cpu-info` (`veto=cable` while plugged is
   expected; the counts cover the time unplugged).
5. After 30 minutes unplugged the phone must still be on (the PMIC watchdog served).

The receiver's supply is off between two paging blocks (EL71, S75): over a night on the network calls
and SMS must arrive at the first try, `fw89 sleep` must show `lost=` and `crc_bad=` near 0 and `rf_off=`
near `blocks=`, and the signal bars must not drop when the screen goes dark.

Expect FW89 with the screen off close to the stock. `fw89 sleep off` lasts until the next start and
needs the console, so set it before unplugging.

### Hardware check: the STM across a sleep

Settles fact 44; FW89's time is right either way.

1. Image, SIM in, on the network, data cable plugged: `fw89 cpu-info reset`, then `fw89 time`
   (note `now` and `rtc`).
2. Unplug the cable, let the screen go off, wait 10 minutes.
3. Plug the cable; at once `fw89 time` and `fw89 sleep`.
4. Δnow − Δrtc must be within ±2 s. Then compare `ms=` with `stm_lost_ms=`: equal within 1 %, the STM
   stops while the oscillator is off; 0, it runs on; in between, it runs slower.

### Hardware check: GSM off, and Bluetooth

- GSM off: current, the crystal correction over time and temperature, key, charger and RTC wake with
  the screen off, and an hour without a watchdog shutdown.
- Bluetooth on (an S75 with GSM off once lost about 6.5 % an hour overnight because Bluetooth kept it
  out of deep sleep; the fix is verified in the emulator only):
  - the log has `controller ready ... sleep=on`; `refused` means the phone still can't sleep with
    Bluetooth on;
  - after a night, `powerd: use` lines with a high `sleep` share;
  - a paired device still connects while the screen is dark, with no `bt: dump`;
  - with a device connected and quiet, `bluetooth: sniff status=00` and a high `sleep` share;
  - attempts to reach an absent paired device back off to 21 minutes, and the screen turning on
    tries at once.
