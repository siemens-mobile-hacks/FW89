# The S65 and S66 stocks stop with a data abort about 10 s after start

- Phone(s): s65 (S65v58), s66 (S66v34); not cx70 (CX70v56 runs on)
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: not rerun; no SGOLD change for it since 2f6ddc8e2e. Filed on
  /workspace/pmb887x-emu, commit 2f6ddc8e2e, binary build-fresh/pmb887x-emu
- Found by: fw89-obex-speed (stock facts for hw/usart-speed.md)
- Rerun 2026-12-21 on emulator 631b8405c5 (qemu ea7781bb72, hwdb 30775c5): unchanged, both
  stocks, same addresses
- Status: open; not established whether a missing model or the stocks' reaction to the board
  model is the cause

## What happens
- Both stocks answer AT from about 4 s after start (CGMM, CGMR, `AT+IPR=?`, `AT^SQWE?`).
- About 10 s after start they stop. The next byte on the serial port gets the stock's exit report
  instead of an answer:
  - S66: `EXIT: 0205:0000`, `FILE: Data_Abort!`, `At address: 0xA08255B4`, `CPSR: 0000011F`,
    `CepId: FFFF`, `ExitString: Address: 0xA08255B4`.
  - S65: the same at 0xA0825598 (CepId 4C00).
- The 2026-12-17 runs gave LR A140C7F8.
- The same happens with nothing sent, with `--battery 0`, with `--gsm off` and `--sim virtual` or
  `none`, and after 60 s of idling.
- Run directly (as sieobex's harness does) the S66 exited with "a_lockal" and the emulator died.
- CX70v56, the same platform build (`M_c65plat_MP_main_1.0`), runs for minutes.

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
(S65: `--device siemens-s65 --flash <copy of S65v58>`, 0xA0825598.)

## Effect on FW89
- hw/usart-speed.md takes its SGOLD facts from the CX70 beyond the S65/S66 lists and first
  answers.
- sieobex's end-to-end tests can't run on the stock S65/S66: CX70 stands in, and that is in turn
  limited by [2026-12-18-usart-rx-request-only-on-arrival.md](2026-12-18-usart-rx-request-only-on-arrival.md).
- FW89 on the S66 is not affected (its own image runs).
