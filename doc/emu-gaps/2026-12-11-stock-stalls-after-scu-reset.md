# After an SCU reset the stock EL71 stalls early and stops serving PM_WADOG

- Phone(s): el71 (s75, s68 not tried)
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19, binary build-fresh/pmb887x-emu
- Found by: the EL71 restart task (2026-12-11)
- Status: open

## Correction, 2026-12-13

The earlier observation of a dark display and no further watchdog edges did
not distinguish a stall from a deliberate switch-off. An EL71v45 RAM restart
with PMIC tracing now shows stock reading END released and requesting power-off
through POWER 0x0E = 0x14 ([watchdog.md](../hw/watchdog.md) fact 33).
The reproducer below calls the pre-reset routine directly. It skips the
restart record written by the normal mode manager (facts 31–32), so it
cannot establish that a stock-initiated normal-mode restart stalls. The earlier
traces without PMIC evidence remain inconclusive.

## Original observation

After a write of SCU_RST_CON = 0 (the stock's own restart, [../hw/watchdog.md](../hw/watchdog.md)
facts 24-30) the boot ROM, the bootcore and the stock firmware start again, but the stock stops
early: it takes PM_WADOG over (0x0D00, 0x0F00 at PC A04D1C08), toggles it once 1.59 s later (a cold
start toggles 2.2 s after the take-over, then every 2.2 s), and then sits in its idle loop
(A00A2B94, SYS mode, IRQ on) for good. Its display isn't touched again and PM_WADOG isn't toggled
again; once every 20 s it reads its restart-record slot (A05488B0 via A05488C4). On a phone the
PMIC would switch it off about 3 s later. It is the same whether the stock itself or FW89 resets,
and with FW89's leftovers in SRAM or not (the record slot is all zero after the stock's run).

## Original expectation

The stock restarts itself this way in normal use (its fatal exit and A0549404's mode changes,
watchdog.md fact 25), so on a phone it starts again. In the emulator a cold start reaches the idle
screen with PM_WADOG toggled every 2.2 s. Something the stock relies on is not in its power-on
state after the emulated reset, or is reset when it shouldn't be (compare
[2026-12-06-rtc-reseeded-at-reset.md](2026-12-06-rtc-reseeded-at-reset.md)); not looked into
further (the emulator is read-only for FW89).

## Minimal reproducer

No FW89 code involved. In the FW89 worktree:

```sh
E="python3 tools/emu/emu.py"
$E start rst --device siemens-el71 --flash $FW89_FULLFLASH_EL71 --trace-io SCU,CGU,EBU,GPIO --trace-time
# wait until build/run/rst/trace.log passes about 30 s of guest time (the idle screen), then:
$E mon rst "gdbserver tcp:127.0.0.1:23889"
gdb-multiarch -q -batch -ex 'target remote 127.0.0.1:23889' -ex 'set $cpsr = 0x600000d3' \
    -ex 'set $lr = 0xA0549EBC' -ex 'set $pc = 0xA054875C' -ex detach
# A054875C is the stock's pre-reset step (PM_WADOG hand-over, flash async, CGU 0), returning
# into its reset routine A0549EBC. Wait 30 s of guest time, then:
grep 'WRITE.*F4300118' build/run/rst/trace.log | tail -4   # take-over, one toggle, nothing more
$E mon rst 'info registers'                                # PC A00A2B94
$E stop rst
```

FW89 RAM boot then *Restart*: `test/emu/restart_test.py --board el71 --mode ram` shows the same
(before and after the 2026-12-11 fix).

## Effect on FW89

Whether the stock starts after FW89's restart can't be checked in the emulator;
`restart_test.py` checks the boot ROM's pass and the stock's PM_WADOG take-over, and that FW89
wrote the stock's restart sequence. The owner's phone decides (tmp/NEXT-el71-restart.txt).

## Patched EL71 control, 2026-12-13

The owner's cable boot case uses EL71v45 with the SD startup hook and Evgr's SDHC
patch 10541 v1.5. With a disposable copy of that flash as `$PATCHED`, the kit's
`ram89.mjs` as `$FW89_RAM_LOADER` and the matching cable payload in the build tree,
run from the repository root

```sh
python3 test/emu/sdboot_test.py --board el71 --name coldhc --flash "$PATCHED" \
  --payload build/el71-ram-debug/fw89-el71.bin --card sdhc
python3 test/emu/restart_test.py --board el71 --mode ram --no-build --name warmhc \
  --base "$PATCHED" --sdcard "$PWD/build/run/coldhc-card.img"
```

With kit `ce611d9`, cold boot on the 4 GiB card reached the FW89 banner at 32.344 s
(115165 baud). Cable boot followed by the menu restart wrote SCU_RST_CON at 76.626 s,
450 ms after the last PM_WADOG edge. The boot ROM ran and the stock took PM_WADOG
over at 76.747 s, then toggled it once. The same stall occurs without 10541 on a
directory card. The RAM test ends at takeover. It cannot demonstrate another SD boot
or reproduce the physical host's serial port across reset. The test now also checks
the EL71 light shutdown before reset, which the old kit fails.
