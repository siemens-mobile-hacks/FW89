# The S66 stock stops at its AMD autoselect with the S29WS256N, where the C75 stock runs

- Phones: s66 (SGOLD layout A stocks); not c75, cx75
- Status: open, reproduced on 631b8405c5; it may be the stock's behaviour and not the emulator's

## What happens

S66v34 on `siemens-s66+flash-0001.227e` (the S29WS256N, 0001:227E:2230:2200, in place of the 880D)
traces "autoselect mode" on FLASH0, 0.12 s from start, goes on to two undefined CS6 accesses
(90000AAA, 90000020) and then answers nothing on its serial port. C75v24 and CX75v25 on the same
part go on: BUSAP0 81B21220 and one AMD configuration write.

## What should happen

S66v34's table holds 0001:227E:2230 as type 0C ([../hw/flash-chips.md](../hw/flash-chips.md) fact
3), as C75v24's does, so the stock should identify the part and go on. No S66 with this part is
known.

## Minimal reproducer

```
tools/emu/emu.py start s66-ws --device siemens-s66+flash-0001.227e --flash <copy of S66v34> --trace FLASH*,EBU
# after 3 s trace.log shows "autoselect mode" and the CS6 read at 90000020, then nothing
tools/emu/emu.py stop s66-ws
```

## Effect on FW89

None on its start: FW89 accepts this part on the S66 (command set 0002, 32 MiB). Not confirmed from
the stock that the S66 supports the part on hardware.
