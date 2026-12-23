# The S65 and S66 stocks stop with a data abort about 10 s after start

- Phones: s65 (S65v58), s66 (S66v34); not cx70 (CX70v56 runs on)
- Status: open, reproduced on 631b8405c5; not established whether a missing model or the stock's
  reaction to the board model is the cause

## What happens

Both stocks answer AT from about 4 s after start. About 10 s after start they stop, and the next
byte on the serial port gets the stock's exit report: `EXIT: 0205:0000`, `FILE: Data_Abort!`,
`At address: 0xA08255B4` (S66) or 0xA0825598 (S65, CepId 4C00), `CPSR: 0000011F`; LR A140C7F8. The
same happens with nothing sent, with `--battery 0`, with `--gsm off`, with `--sim virtual` or
`none`, and after 60 s of idling. CX70v56, the same platform build (`M_c65plat_MP_main_1.0`), runs
for minutes.

## What should happen

The stocks run on the owner's S65 and S66.

## Minimal reproducer

```
tools/emu/emu.py start ab --device siemens-s66 --flash <copy of S66v34> --serial
sleep 25
tools/emu/emu.py serial ab --send 'AT\r' --expect 'OK|Abort' --timeout 10
tr -c '[:print:]' '\n' < build/run/ab/serial.log   # EXIT: 0205:0000 ... Data_Abort! ... 0xA08255B4
tools/emu/emu.py stop ab
```

## Effect on FW89

- [../hw/usart-speed.md](../hw/usart-speed.md) takes its later SGOLD facts from the CX70.
- sieobex's end-to-end tests run on the CX70 instead, which has its own limit
  ([2026-12-18-usart-rx-request-only-on-arrival.md](2026-12-18-usart-rx-request-only-on-arrival.md)).
- FW89's own images run on both.
