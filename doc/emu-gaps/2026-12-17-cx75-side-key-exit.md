# The CX75 stock leaves its code at PC 1418 after its [4,10] side key is held at idle

- Phones: cx75
- Status: open, reproduced on 631b8405c5; it may be the stock's behaviour and not the emulator's

## What happens

CX75v25 at idle (virtual SIM). A short press of the key at [4,10] (QEMU `kp_add`, the emulator
board's VOLUME_UP; stock code 14) shows "An error occurred!". Held for 2 s, about 8 s later the CPU
leaves the stock (`-d cpu_exit`: PC 00001418, LR 00001598, system mode, R7 F4500000, R9 F0000000)
and the emulator exits. The last traced accesses are an ordinary DSP command exchange (DSP_COM_SET
1, PC A0AE6B30).

## What should happen

Not known: no hardware run. A stock fault would restart the phone through the reset vector, not stop
the CPU at 1418.

## Minimal reproducer

```
tools/emu/emu.py start cx75-key --device siemens-cx75 --flash <copy of CX75v25> --trace-io DSP,PMIC --trace-time
tools/emu/emu.py wait cx75-key --seconds 60
tools/emu/emu.py key cx75-key kp_add:2000
sleep 8; tools/emu/emu.py stop cx75-key     # trace.log ends in "CPU Exit ... R15=00001418"
```

## Effect on FW89

None on its own code. It leaves open what the CX75's side keys do
([../hw/sgold-board-facts.md](../hw/sgold-board-facts.md) fact 14).
