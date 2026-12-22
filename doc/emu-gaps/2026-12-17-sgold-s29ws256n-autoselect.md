# The S66 stock stops at its AMD autoselect with the S29WS256N, where the C75 stock runs

- Phone(s): s66 (SGOLD layout A stocks); not c75, cx75
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: rerun on a copy of S66v34: still stops 0.12 s from start; the trace now goes
  on past the autoselect (F0 back to read array) to two undefined CS6 accesses (90000AAA, 90000020)
  before it stops. Filed on /workspace/pmb887x-emu-bt, commit b843c39334, binary build/pmb887x-emu
- Found by: the flash-chips analysis (doc/hw/flash-chips.md fact 10)
- Rerun 2026-12-21 on emulator 631b8405c5 (qemu ea7781bb72, hwdb 30775c5): still stops
  after the autoselect and the CS6 read at 90000020, but the emulator keeps running and the phone
  answers nothing on its serial port
- Status: open; not established that it is an emulator gap rather than the stock's behaviour

## What happens
S66v34 on `siemens-s66+flash-0001.227e` (the S29WS256N, 0001:227E:2230:2200, in place of the
880D) traces "autoselect mode" on FLASH0 and the CPU exits at PC A082CF4C, 0.12 s from start.
C75v24 and CX75v25 on the same part go on: BUSAP0 81B21220 and one AMD configuration write.

## What should happen
S66v34's table holds 0001:227E:2230 as type 0C (flash-chips.md fact 3), as C75v24's does, so the
stock should identify the part and go on. No hardware evidence: no S66 with this part is known.

## Minimal reproducer
```
tools/emu/emu.py start hw-flash-s66-ws --device siemens-s66+flash-0001.227e \
    --flash <copy of S66v34> --trace FLASH*,EBU
# after 3 s: the instance has exited; trace.log ends in "autoselect mode"
tools/emu/emu.py stop hw-flash-s66-ws
```

## Effect on FW89
None on its start: FW89 runs every SGOLD die on the slowest asynchronous timing and accepts this
part on the S66 (command set 0002, 32 MiB). Left undone: confirming from the stock that the S66
supports the part on hardware.
