# USART1 SIR has no optical peer in pmb887x-emu

- Phone used to reproduce the gap — S75, stock v47 clean image
- Emulator — `/workspace/pmb887x-emu-latest/build/pmb887x-emu` at `902ba35e62`
- Status — open

## What happens

The stock S75's infrared setting produces the expected GPIO 55 shutdown waveform
and programs USART1 for asynchronous SIR reception. The platform exposes the USART
registers and GPIO operations. The USART mode-2 timing in
`qemu/hw/arm/pmb887x/usart.c` (`usart_frame_bits`) uses the ordinary async character
length. The `USART_PMW` MMIO handlers only store and return the register value. The
S75 board has no optical transceiver or peer endpoint connected to USART1.

The S75 initially listens at 9600 bit/s. After about 5 s without a peer it routes
GPIO 16 to the external interrupt and gates USART1. Turning off the menu setting
restores SD high. This reproduces the local register behavior and can be compared
against [the stock sequence](../hw/irda.md#usart1-setup-and-lifetime).

## Minimal reproducer

From the FW89 directory, boot a temporary copy of the v47 stock.

```sh
python3 tools/emu/emu.py start s75-sir --device siemens-s75 \
    --flash /workspace/fullflashes-untracked/rSIEMENS_S75_v47_clean.bin \
    --gsm off --sim virtual --trace-io USART1,GPIO --trace-time
```

Use the monitor keys or the emulator UI to open **Setup → Connectivity →
Infrared port** (`Перед.данн.` and `Инфракр.порт` on the Russian v47 image).
Enable it, wait at least 6 guest seconds, then disable it. The middle key selects
the setting. Stop the instance and examine the writes.

```sh
python3 tools/emu/emu.py stop s75-sir
rg 'WRITE.*(GPIO_PIN55_IR_SEL|USART1_(CON|CLC|BG|FDV|TMO))' build/run/s75-sir/trace.log
```

Expected local evidence includes SD toggling, `CON=0x8802`, `BG=0x77`,
`FDV=0x16B`, and `TMO=0x29`. Idle leaves SD low and gates the USART clock.
Disable returns SD to `0x0700` (manual output high).

## What an optical model would allow

A peer endpoint with SIR half-duplex timing, GPIO SD gating, and an RX indication
when USART1 is clock-gated would let FW89 test discovery, turnaround, data exchange,
and wake from listening. A byte-level backend can test framing and link behavior
with timing supplied by the model. Pulse width and electrical compliance still
need physical measurements against the port described in
[the S75 service diagram](../hw/board-s75.md#serial-port-irda-test-points-jtag).
