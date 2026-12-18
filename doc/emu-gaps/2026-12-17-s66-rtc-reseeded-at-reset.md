# The S66's RTC is reset at every emulator start: a time survives no power cycle

- Phone(s): s66 (every PMB8875 board; the PMB8876's are in
  [2026-12-06-rtc-reseeded-at-reset.md](2026-12-06-rtc-reseeded-at-reset.md))
- Emulator: /workspace/pmb887x-emu, commit 94f78e70aa (qemu 89abb4ee89), binary
  /workspace/pmb887x-emu/build-fresh/pmb887x-emu
- Found by: S66 RTC task (owner, 2026-12-17: "time resets on every boot on S66")
- Status: fixed in pmb887x-emu 2f6ddc8e2e (qemu 8016c441f0, "pmb887x: rtc: retain registers
  across chip resets"): the RTC's registers are seeded once (oscillator on, `CNT` from the host)
  and kept across system resets, and only an SCU RTC reset clears them (with RTCBAD). With it,
  `test/emu/sgold_rtc_test.py` sets 01.01.2030 in Settings, resets, and reads
  `rtc: 32 kHz clock running, time ok 1893539521`. Main (232fa55d) on the same binary shows
  00:00, Sun 6 Dec after the reset.

## What happens

`siemens-s66` uses the same RTC model as the SGOLD2 boards (`qemu/hw/arm/pmb887x/board.c`, the
`RTC` module; `rtc.c` `rtc_reset()`). At every machine start and system reset it sets `CTRL` = 0,
`CON` = RUN | PRE, `ALARM` = 0xFFFFFFFF and `CNT` from the host's clock. So the emulator can't
show what FW89 and the stock do with an RTC that kept running while the phone was off:

- FW89's S66 image prints `rtc: 32 kHz clock started, time ok` at every start, never `running`,
  and always pays the 700 ms oscillator wait;
- a time set in the UI (`clock_settime()` → `CNT`, `ALARM` 0xFFFFAD00) is replaced by the host's
  time after `mon system_reset`;
- RTCBAD (a supply drop with the registers kept) can't be produced at all.

## What should happen

The RTC's registers live on the RTC's supply, which stays up while the battery is in (the owner's
S66 read `CLC` 3, `CTRL` 0 only after battery pulls, [../hw/rtc.md](../hw/rtc.md) fact 22). The
S66 stock checks `CTRL` (`rtc_start_32k_osc` A0B20114) and the counter (`rtc_status` A0B1FDA0,
`rtc_linear_counter_validate` A0B1FCDC) at every start, and keeps the time unless they show a lost
supply ([../hw/rtc.md](../hw/rtc.md) facts 16-20). Expected: seed from the host only at the first
start, and keep the registers across system resets and emulated power-key starts.

## Minimal reproducer

```sh
python3 tools/fw89.py build --board sgold-132x176
FW89_FULLFLASH_S66=... test/emu/sgold_full.py --board s66 --name gap-rtc --no-build
cp build/run/gap-rtc/flash.bin tmp/gap-flash.bin    # the S66 image on a copy of the fullflash
E="python3 tools/emu/emu.py"
$E start gap-rtc2 --device siemens-s66 --flash tmp/gap-flash.bin --serial
$E wait gap-rtc2 --serial 'fw89_main: powerd' --timeout 120
$E mon gap-rtc2 system_reset
$E wait gap-rtc2 --serial 'rtc: 32 kHz clock' --timeout 120
grep -a 'rtc: 32 kHz' build/run/gap-rtc2/serial.log
$E stop gap-rtc2
```

Seen 2026-12-17: `rtc: 32 kHz clock started, time ok` twice. The second start found `CTRL`
without PU32K and CLK32KEN; on the phone with the battery in it would print `running`.

## Effect on FW89

Before the fix, the time surviving a power cycle on the SGOLD was checked only by the host test
`test/host/hal/test_rtc.c` (`hal.test_rtc_pmb8875`), on a fake RTC that keeps its registers.
Since the fix, `test/emu/sgold_rtc_test.py` checks it in the emulator as well.
