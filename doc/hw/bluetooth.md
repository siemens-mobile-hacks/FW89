# EL71 Bluetooth UART

The driver in `hal/src/usart/bt_uart.c` serves the EL71 only. The shared
240×320 image returns `-ENODEV` on E71. One service thread owns the port
from `platform_bt_open()` through `platform_bt_close()`. H4 framing and
the initial HCI Reset command belong to that thread.

## Connections

The EL71 board notes [identify the PMIC reset and pin assignments](board-el71.md).
The BSP's `lib/data/pmb8876.cfg` gives the alternate functions. The emulator
BSP at revision 7a6bccba5d connects a BRF6150 to USART1.

| Signal at the phone | GPIO | Mode |
|---|---:|---|
| BT_RX | 16 | USART1 RXD input ALT0 |
| BT_TX | 110 | IRDA_TX output ALT2 for USART1 TXD |
| BT_RTS | 18 | USART1 RTS output ALT0 |
| BT_CTS | 19 | USART1 CTS input ALT0 |

GPIO 17 remains LIGHT_PWM3. The serial console uses USART0 independently.
D1094XX OUTPORT drives NSHUT_DOWN. The EL71 [stock PMIC trace](pmic-stock-writes.md)
shows writes of 0x02 and 0x06 to register 0x58. The RAM write filter
permits those two values for this controller on EL71.

## Operation and limits

The driver holds reset low for 10 ms, selects 115200 baud 8N1 with hardware
RTS/CTS and releases reset. After 80 ms it waits for active CTS, with a
250 ms deadline measured from release. The BRF6150 model at QEMU 650b85d36e
takes 72.5 ms to boot and defaults to plain H4 with sleep disabled. No
vendor patch or baud change is sent. Closing disables RX interrupts, holds
reset low, stops USART1 and restores all four pins. Startup failures after
pin reconfiguration follow that same cleanup path.

The RX interrupt drains bytes into a 1 KiB ring. If the ring fills, the
driver masks RX interrupts and lets hardware stop the sender at six of
eight FIFO slots. A subsequent read makes room and unmasks RX. A framing
error or overrun fails the stream. The service must close and reopen on
failure. A stuck transmit FIFO fails after 250 ms without progress.

The test `hal.test_bluetooth_uart` exercises the transport on simulated
registers. The emulator returned a Bluetooth address through the integrated
service. No physical EL71 was tested. Real power rail requirements, vendor
initialization, controller sleep and Bluetooth voice routing remain unverified.

## Diagnostics

Opening logs the FPI1 clock, divider, PMIC OUTPORT readback and the four
pins' prior settings, then the time to CTS. Any transport failure (no CTS,
PMIC write, transmit stall, framing or overrun) logs `bt: dump` lines with
the byte counters, USART1 registers, pin registers and OUTPORT. The
service logs each setup step, any HCI status code or non-H4 bytes, and the
final error. `fw89 bt on|off|status|dump` drives the same service from the
debug console.
