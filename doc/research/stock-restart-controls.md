# Stock switch-off after SCU reset with a cleared restart record

- Phones tested were EL71v45 and S68v52.
- Initially reported 2026-12-11. Reclassified 2026-12-13 after paired stock controls.
- The separate [PMIC window model gap](../emu-gaps/2026-12-11-restart-hides-pmic-window.md) remains open.

## Correction

The original EL71 test entered the stock pre-reset routine directly. It skipped
the mode manager's restart request. A single post-reset watchdog toggle and
subsequent idle loop looked like a stall. PMIC tracing with the same cleared
record showed a deliberate switch-off request. Providing a normal request
restored sustained watchdog service on both boards with END released.
See [watchdog facts 31–34](../hw/watchdog.md#paired-stock-restart-controls-fact-34)
for the measured results. This comparison used only stock firmware in the
emulator and left the emulator unchanged.

## Reproduce the paired controls

Use a fresh emulator copy of the same stock flash per run. For EL71v45 start
the emulator and wait for `Startup: ONLINE deactivated` in its trace.

```sh
E="python3 tools/emu/emu.py"
$E start rst --device siemens-el71 --flash "$FW89_FULLFLASH_EL71" --sim none --rw \
  --trace-io SCU,GPIO,PMIC --trace-time
$E mon rst "gdbserver tcp:127.0.0.1:23889"
```

In `gdb-multiarch` run the following on the emulated CPU. Use zero for both
values on the first run and the values below on the second. The eighth byte
is zero in both controls. FW89 itself writes only seven bytes.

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

For S68v52 use `siemens-s68` and its own flash, break first at A018E35C,
write only the lower slot, set LR to A01FC95C and PC to A01FB37C. Break
at the selector A01FB554, read the input at A8D67840 and the four decoded
bytes at A8D67858. The normal run also reached A01FC1E4 with mode and
argument at A8D67840. After detaching, inspect SCU_RST_CON, KP_IN0, PMIC
POWER and the intervals of writes to 0xF4300118 in `build/run/rst/trace.log`.
Stop each instance with `python3 tools/emu/emu.py stop rst`.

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
over at 76.747 s, then toggled it once. The same pattern occurred without 10541
on a directory card. The old test ended at takeover and could not establish
another SD boot. Current tests check the EL71 light shutdown before reset and
continued stock watchdog service on an unpatched flash. The old kit predates
both the light guard and the normal-mode request.
