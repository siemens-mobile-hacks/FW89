# USART1 SIR has no optical peer

- Phones: s75 and the other boards with an IrDA transceiver
- Status: open, seen in the source and board files of 631b8405c5

## What happens

The registers and GPIO operations are there, but the USART's mode-2 frame timing (`usart_frame_bits`
in `qemu/hw/ifx/usart/usart.c`) is that of an ordinary asynchronous character, `USART_PMW` is only
stored, and no board connects an optical transceiver or peer to USART1.

The stock S75's infrared setting gives the expected local behaviour
([../hw/irda.md](../hw/irda.md#usart1-setup-and-lifetime)): GPIO 55 shutdown waveform, SIR reception
at 9600 bit/s, and after about 5 s without a peer GPIO 16 on the external interrupt with USART1
gated. Turning the setting off restores SD high.

## What should happen

A peer endpoint with SIR half-duplex timing, GPIO SD gating and an RX indication while USART1 is
clock-gated would let discovery, turnaround, data exchange and wake from listening be tested. Pulse
width and electrical compliance still need measurements on a phone.

## Minimal reproducer

```sh
python3 tools/emu/emu.py start s75-sir --device siemens-s75 --flash <copy of S75v47> \
    --gsm off --sim virtual --trace-io USART1,GPIO --trace-time
```

Open **Setup → Connectivity → Infrared port** (on a Russian v47 image `Перед.данн.` and
`Инфракр.порт`), enable it with the middle key, wait at least 6 guest seconds, disable it, stop the
instance and look at the writes:

```sh
rg 'WRITE.*(GPIO_PIN55_IR_SEL|USART1_(CON|CLC|BG|FDV|TMO))' build/run/s75-sir/trace.log
# SD toggling, CON=0x8802, BG=0x77, FDV=0x16B, TMO=0x29; SD 0x0700 (manual output high) after disabling
```

## Effect on FW89

IrDA can be checked only up to the register sequence, and frames only on the host.
