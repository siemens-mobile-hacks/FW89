# The CX75 stock's emulator stops at PC 1418 after its [4,10] side key is held at idle

- Phone(s): cx75
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: no keypad or board change for it since 2f6ddc8e2e; not rerun. Filed on
  /workspace/pmb887x-emu, commit 2f6ddc8e2e, binary build-fresh/pmb887x-emu
- Found by: the SGOLD board extractors (doc/hw/sgold-board-facts.md fact 14)
- Rerun 2026-12-21 on emulator 631b8405c5 (qemu ea7781bb72, hwdb 30775c5): unchanged; the
  emulator exits after the key is held for 2 s at idle
- Status: open; not established that it is an emulator gap rather than the stock's behaviour

## What happens
CX75v25 at idle (virtual SIM). A short press of the key at bsp [4,10] (QEMU `kp_add`, the bsp's
VOLUME_UP; stock code 14) shows "An error occurred!". Holding it for 2 s: about 8 s later the CPU
leaves the stock (`-d cpu_exit`: PC 00001418, LR 00001598, system mode, R7 F4500000, R9 F0000000)
and qemu exits; the instance is gone. The last traced accesses (DSP, PMIC) are an ordinary DSP
command exchange at 70.675 s (DSP_RAM+A, DSP_COM_SET 1, PC A0AE6B30). Twice reproduced.

## What should happen
Not known: no hardware run. On hardware a held side key at idle starts whatever the stock gives
code 14 (the S75 stock's camera key, doc/hw/keypad.md fact 18); a stock fault would restart the
phone through the reset vector, not stop the CPU at 1418.

## Minimal reproducer
```
tmp/emu-slot.sh bash -c 'tools/emu/emu.py start cx75-key --device siemens-cx75 \
    --flash <copy of CX75v25> --trace-io DSP,PMIC --trace-time;
  tools/emu/emu.py wait cx75-key --seconds 60; tools/emu/emu.py key cx75-key kp_add:2000;
  sleep 8; tools/emu/emu.py stop cx75-key'
# build/run/cx75-key/trace.log ends in "CPU Exit ... R15=00001418"
```

## Effect on FW89
None on FW89's own code. It leaves open what the CX75's side keys do (sgold-board-facts.md
fact 14), so whether the bsp's VOLUME_UP/VOLUME_DOWN names fit the CX75, M75 and CF75.
