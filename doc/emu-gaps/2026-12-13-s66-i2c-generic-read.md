# S66: the emulator accepts an I²C register read that the real PMIC bus rejects

- Phone(s): s66
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: the I2C v1 model is unchanged since it was filed (source). Filed on
  /workspace/pmb887x-emu-bt, commit b843c39334 (qemu 650b85d36e, bsp 7a6bccba5d), binary
  /workspace/pmb887x-emu-bt/build/pmb887x-emu
- Found by: S66 RAM hardware session 2026-12-13 (FW89 9915e5ad-dirty diagnostic payload)
- Status: open

## What happens

Before the fix, `hal_s66_speaker()` read the D1094xx ID (register 00) with the generic
`read_bytes()` in `hal/src/i2c/sgold_light.c`. It sends the register with CI=2 and SETBUM, waits
for IRQD, sets SETRSC, writes `ADDRESS | 1` to RTB, then sets CLRTRX, SETSTP and SETACKDIS. It
acknowledges each received byte by clearing IRQD and reads RTB after the next IRQD. It does not
check CO or LRB.

- **Emulator:** the read returns FC, and the speaker writes that follow (5B…50, with the same
  begin/RTB/IRQD sequence) succeed. `test/emu/sgold_audio.py --board s66 --ram` passes.
- **Owner's S66, hwid 333, cable RAM boot at 26 MHz** (`FW89-hw/logs/s66-diag-1.log`): every one of
  10 attempts failed at the ID read, before any write:
  `S66 speaker on ok=0 id=00/0 failed_reg=-1 50=00 42=00 readback=0`. In the same boot, the
  backlight's `s66_transfer()` on the same bus, address and register 00 read FC and
  wrote 07/12/13/14 correctly.
- In the earlier undiagnosed run (`FW89-hw/logs/s66-keys-before-after.log`), after several
  playback attempts with the generic path, the next `s66_transfer()` calls failed in the
  `register` phase with `SYSCON=04880012` (registers 12, 13 and 07). The light then latched off.
  The emulator never leaves the bus in a state that `s66_transfer()` cannot recover from.

The log does not show which step of `read_bytes()` fails on hardware, because it does not log
SYSCON.

## What should happen

The emulator should reject the transfers that real hardware rejects. The stock S66 polling
transfer (doc/hw/pmic-stock-writes.md, "S66 diagnostic light subset" and "S66 user-requested
switch-off", A1131B6C–A1131CC0) works on the handset, and so does FW89's `s66_transfer()`,
which follows it. It checks CO and LRB after each phase, clears CI before the data phase,
and acknowledges a received byte by accessing RTB. Clearing IRQD alone is not the
receive handshake. Hardware evidence: the two logs above, from one handset.

## Minimal reproducer

Build an S66 RAM payload at FW89 9915e5ad with only the diagnostic logging of the speaker
(the commit that switches `hal_s66_speaker()` to `s66_transfer()` reverted), then:

```sh
python3 test/emu/sgold_audio.py --board s66 --name s66-generic-i2c --ram --no-build
grep -a 'S66 speaker' build/run/s66-generic-i2c/*.log
# emulator: S66 speaker on ok=1 id=fc/1 ... 50=83   hardware: ok=0 id=00/0
```

## Effect on FW89

- The S66 speaker passed every emulator test but was silent on the phone. Playback failed with
  -EIO, so the player showed no progress. Since the fix, FW89 uses only `s66_transfer()` for
  S66 PMIC access. That transfer follows the stock sequence and is not a workaround. The
  emulator still cannot catch a regression back to the generic sequence on S66.
- A hardware-only I²C failure can also break the backlight for the rest of the session.
- The flash image's switch-off kept the generic ID read until 2026-12-18. It passed in the
  emulator and failed on the owner's S66 (build 90564586, "power: S66 PMIC switch-off request
  failed"; the phone kept running). `hal_sgold_power_off()` now uses `s66_transfer()` too.
