# EL71, E71, S75 and S68 Bluetooth UART

The driver in `hal/src/usart/bt_uart.c` serves the EL71, the E71, the S75 and
the S68, which have the same BRF6150 wiring
([board-e71.md](board-e71.md) facts 6-9, [board-s75.md](board-s75.md) facts
40-41, [board-s68.md](board-s68.md) fact 57). Other boards get `-ENODEV`. It is
built into both SGOLD2 images (`FW89_IMAGE_HAS_EL71 || FW89_IMAGE_HAS_S75`). One service thread owns the port
from `platform_bt_open()` through `platform_bt_close()`. H4 framing and
the initial HCI Reset command belong to that thread.

## Connections

The EL71 board notes [identify the PMIC reset and pin assignments](board-el71.md);
the E71's schematic has the same nets ([board-e71.md](board-e71.md) facts 6, 7).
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
permits those two values for this controller on EL71 and E71.

## The S75 and S68 (2026-12-15)

The chip and its nets are the EL71's; the BSP's `siemens-sg2-x75.toml` names the same pins
(GPIO 16, 110, 18, 19, CLK32 on DSPIN0, PCM on I2S1_CLK0/RX/TX/WA0). Two things differ from the
EL71:

- The S75's IrDA transceiver shares USART1's receive line (board-s75.md fact 40); its shutdown
  is `IR_SEL` (T_OUT12, GPIO 55). The stock S75v52's start-up table drives GPIO 55 high (0x700,
  output), as FW89's table does; FW89 never writes it again.
- **The stock carries the EL71's start code.** S75v47 has the EL71's USART1 Bluetooth driver
  (EL71 A0533BEC–A0535500; S75v47 A021E160, 3054 of 3210 halfwords; S68v52 A01E66D8, 3054), the
  function that sends the vendor init (`bt_uart_start`, EL71 A0534810 → S75v47 A021ED84, S68v52
  A01E73E8; the vendor-command sender 129 of 130), the BT pin set-up (EL71 A04D1884, S75v47
  A01CD6C0, S68v52 A018DF34: 62 of 62) and the USART1 115200 init (EL71 A04C351C, S75v47
  A01BE974, S68v52 A017FB74: 240 of 242) (`tools/re/locate.py` against `/es89/EL71`). So the
  sequence of the table below is in their code, instruction for instruction as far as those
  functions go; what is not known is what calls it.
- **The stock's own start is not known.** In the emulator the stock S75v52 (40 s, `--gsm off`)
  and S68v52 (12 s off, 25 s on the default cell), nor S75v52 on a cell with the emulator's desktop
charger and keys pressed from 30 s to 80 s (2026-12-15 evening; no CHARGE_CONTROL write beyond
the boot's 00, 08, 00 either), never start Bluetooth: PMIC 0x58 is written
  02 once, in `pasic_init`'s burst over the shadow (S75 0.188 s, S68 0.267 s), `CLK32K_EN` is
  never set, the BT pins keep the start-up table's values and USART1 is only initialised idle
  ([emu gap](../emu-gaps/2026-12-15-s75-s68-no-brf6150.md)). The table of "Stock EL71 v45 start"
  below is therefore the EL71's and the E71's, not theirs.

FW89 drives the S75 and S68 with the EL71's sequence unchanged. It is unverified: the emulator
has no controller for them (the start fails at `step=transport`), and no hardware run was made.
The local name is `FW89 S75` / `FW89 S68`. In a RAM boot the PMIC allow-list has no OUTPORT
value for these two phones (the stock there writes only 02, at its start), so the start fails at
the reset write; only flash images start Bluetooth on them.

## Operation and limits

Before the reset pulse the driver routes GPIO 61 (DSPIN0) to the CGU's
CLK32 output (ALT1) and sets `CGU_CON2.CLK32K_EN`, as stock does. Both stay
on after close. On the S75 the W2182 uses the same clock and the stock turns it off for each
panel session ([w2182.md](w2182.md) facts 26, 40), so both drivers go through
`hal_clk32_request()`/`hal_clk32_release()` (`hal/include/hal/clk32.h`), which count users
like the stock's clock-manager clients (inference): the driver's first open takes a hold it never gives back, and the
W2182's bypass then no longer clears the bit. The driver holds reset low for 10 ms, selects 115200 baud 8N1 with hardware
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

The tests `hal.test_bluetooth_uart_sgold2-240x320` and
`hal.test_bluetooth_uart_sgold2-132x176` exercise the transport on simulated
registers, on every board of each image. The emulator returned a Bluetooth address through
the integrated service. A physical EL71 reached Ready and PAN with the CLK32
setup below, and the owner confirmed Bluetooth working on their EL71
(2026-12-15). On the E71 it is unverified on hardware: the emulator's
`siemens-e71` has no BRF6150 ([emu gap](../emu-gaps/2026-12-15-e71-no-brf6150.md)).
Vendor initialization, controller sleep and Bluetooth voice routing remain
unverified.

## Diagnostics

Opening logs the FPI1 clock, divider, PMIC OUTPORT readback and the four
pins' prior settings, then the time to CTS. Any transport failure (no CTS,
PMIC write, transmit stall, framing or overrun) logs `bt: dump` lines with
the byte counters, USART1 registers, pin registers and OUTPORT. The
service logs each setup step, any HCI status code or non-H4 bytes, and the
final error. Every start ends with one line, in the release image's
`dmesg.log` too: `bluetooth: controller ready board=<b> bdaddr=<addr>
hci=<v> rev=<r> lmp=<v> sub=<s> mfr=<m>` (HCI Read Local Version; `unknown`
if the controller refuses it; mfr 13 is Texas Instruments) or `bluetooth:
start failed board=<b> step=<transport|hci-reset|read-address|write-name|write-class|write-scan>
error=<-errno>`, after the transport's own `bt:` lines (`bt: no CTS …` and
the `bt: dump` registers). `fw89 bt on|off|status|dump` drives the same
service from the debug console (debug images only).

## Stock EL71 v45 start, traced in the emulator

Emulator trace of unmodified EL71v45 (`--trace-io USART1,PMIC,GPIO,SCU,CGU`,
2026-12-13). Stock starts the controller during boot, about 2.2 s in:

| Time (s) | Access | Code |
|---|---|---|
| 0.136 | GPIO 61 = 0x20: output ALT1 (CLK32) | 0xA04D65B8 |
| 2.2037 | `CGU_CON2` \|= 0x01000000 (`CLK32K_EN`), on for the rest of the run | 0xA054EAA0, from the clock-domain table `clock_domain_set_state` 0xA054E494 |
| 2.2037 | PMIC 0x58 = 0x02 (reset low) | |
| 2.2039 | GPIO 16 = 0x201, 110 = 0x230, 18 = 0x210, 19 = 0x201 | 0xA04D1884 |
| 2.2039 | USART1 CLC = 0x200, BG = 9, FDV = 0x16B: 115200 baud. FCCON 0x700, flow control off | 0xA04C351C |
| 2.2040 | PMIC 0x58 = 0x02, then 0x06 (reset released) | |
| 2.2766 | CTS active; first command `01 36 FF 04 00 10 0E 00` (vendor 0xFF36, 921600 baud) | 0xA05348FC |
| 2.2779 | Switch to BG = 0, FDV = 0x122 (921600), then vendor commands 0xFE37, 0xFE42 | 0xA04C3524 |

The USART1 driver at 0xA0533BEC–0xA0535500 is USART1-only, with handlers for RX,
autobaud start and autobaud detection. FW89's divider (CLC RMC 1, BG 27,
FDV 0x1FC) gives the same 115200 baud. FW89 sends HCI Reset first and stays at
115200.

On the phone, FW89 9915e5ad without CLK32 released reset and saw CTS after
130 ms. It sent HCI Reset (4 bytes left the FIFO) and received nothing in 2.5 s:
no bytes, no framing or overrun error. The emulator's BRF6150 answers without
CLK32, so emulator runs could not show this.

FW89 badc9a8b, with CLK32 enabled before reset, on the same EL71
(2026-12-13): CTS after 90 ms, HCI Reset and setup succeeded, the service
reached Ready, and PAN to an Android phone worked. `CGU_CON2` read 21002023
and GPIO 61 read 0x220 (ALT1 output, CLK32).
