# PMB8876 USB mass storage

FW89 uses the device controller and the MSC control endpoint in the MIT
pmb887x-dev BSP. For disk access the reference is
[recovery89 at 38ac839](https://github.com/siemens-mobile-hacks/recovery89/tree/38ac839bc8bc9965fbfec18f3fa4e3a28a1f1260).
For attachment follow the [CDC ACM example](https://github.com/siemens-mobile-hacks/pmb887x-dev/blob/6d3f8668b68924247c8606a6d00012020f94764d/examples/usb-cdc-acm/main.c).
The example and its USB library sources match FW89's BSP at 8c288420.

* `usb_clk48m_enable` selects PLL (7, 1), phase 4 (4, 2) and CLK48M DIV1.
  FW89 sets the PLL at [boot](clocks.md) while running from SRAM.
  During USB, phase 4 is 104 MHz × 12 / 26 = 48 MHz (CGU_CON0 0x2220080B).
  The [card clock](mmci.md) and camera CLKOUT2 share that phase.
* BSP [lib/usb.c](https://github.com/siemens-mobile-hacks/pmb887x-dev/blob/6d3f8668b68924247c8606a6d00012020f94764d/lib/usb.c)
  pulses SCU_RST_REQ.USB, sets USB_CLC to 0x100, disables USB_CONTROL and
  sets only DRIVE_ENABLE for 90 ms. Then it enables the controller.
  After endpoint zero is ready, assert USBHS1, drive SERIAL_EN low and
  set USB_CFG to PHY_ENABLE | DRIVE_ENABLE. See the EL71
  [switch](board-el71.md) and the S75 [connector](board-s75.md).
  The S75 uses the stock connector sequence described below. All phones
  restore the saved connector settings on detach.
* Use the BSP's `usb_msc_start` for the mass storage descriptors and the
  shared control path in `lib/usb-cdc-acm.c`. The default bulk endpoints
  are IN 1 and OUT 2 (slots 2 and 3). Read each slot's byte count and
  commit only short packets. A full IN packet drains when the slot has
  64 bytes free again. Finish CONFIG writes before filling the FIFO, as a
  host IN can change its data toggle immediately. FW89 uses programmed I/O
  because channel 2, used for USB DMA in recovery89, serves the display.

## Stock supply traces

On 2026-12-20, started copies of the stock images with
`tools/emu/emu.py start NAME --device siemens-MODEL --flash COPY --accessory usb-cable
--trace-io PMIC --trace-time` and changed IO_CONNECTOR's accessory to none.
The PMIC trace reports register and phone time, without a writer PC.

| Phone | SUPPLY_ENABLE_2 (0x07) before USB | USB attached | Removed |
| --- | --- | --- | --- |
| EL71 | 09 | 0B at 1.611 s | 09 at 20.687 s |
| S75 | 09 | 0B at 1.397 s | 09 at 13.293 s |
| S68 | 09 | 0B at 2.501 s | 09 at 14.848 s |
| E71 | 09 then 0D | 0F at 1.436 s | 0D at 19.791 s |

All four set bit 1 (USBHS1_EN). E71 also uses bit 2 for VBOOST. In a
second run with USB left connected, its backlight went off at 25.269 s
and the stock wrote 0B, retaining USBHS1.

## Diagnosing a stalled attachment

`usb: pull-up requested` means the PMIC bit was requested and read back. The sector counts follow
host configuration. If configuration stalls, `usb: waiting` reports the
controller generation change, address, PMIC supply and read result,
SERIAL_EN and USB_CFG. In emulator 631b8405c5 an S75 with no USB/IP
host can still report a reset at address zero when the PHY is cycled. Reproduce with
`test/emu/usb_test.py --board s75 --name usb-idle --no-host`.
After three quiet seconds the phone retries once. The ordinary test
without `--no-host` exercises enumeration, disk I/O, eject and reconnect.

### S75 connector order

On 2026-12-22, traced S75v40 with the same options as v52 below, both
with a USB cable at boot and on a change from data-cable to usb-cable.
At boot A01CBADC drives SERIAL_EN high (0x700). On insertion A01CBEC4
parks AC_CTS, AC_DCD, AC_RTS and AC_RX at 0x8100 and AC_TX at 0x100.
During hot plug this ends at 8.376823 s. A01CBBEC sets AC_RTS to
0x003 and AC_DCD to 0x500, then A01CBF00 sets AC_DCD to 0x700.
The controller sequence starts at 8.446137 s, about 69 ms after
releasing TX. With the cable at boot the gap is about 968 ms.

| Order | S75v40 write | PC |
| --- | --- | --- |
| 1 | SCU_RST_REQ.USB set then clear | A02243A0, A02243AC |
| 2 | USB_CLC = 0x100 | A02243B8 |
| 3 | SERIAL_EN = 0x500 | A02243C4 |
| 4 | USB_CFG = 3, USB_CONTROL = 1 | A02243CC, A02243D0 |
| 5 | USB_DEVICE_ADDRESS = 0, then FIFO setup | A02243D8, A02243EC, A0224400 |
| 6 | SUPPLY_ENABLE_2 = 0x0B | PMIC trace, 8.446362 s |

FW89 parks RX and TX before the 90 ms disconnect so console traffic
cannot drive D+ through Z1501. The S75 then isolates the UART, enables
the PHY and controller, prepares endpoint zero and asserts USBHS1 last.
The v40 boot trace with `--trace-io I2C,PMIC --trace-time` shows an
auto-incrementing supply write. At 0.187548 s A025DBA0 programs five
bytes and A025D408 sends 0x090D0662, i.e. address 0x31 for write,
register 06, then 0D and 09. Register 08 gets 00 (RF off) in the same
transaction. The stock changes 06 to 1D later. At USB attach the same
PCs send three bytes, 62 07 0B. The UART and USB timing is in the
separate controller trace above.

FW89 used to start at 06=1D and first write 07=09 on cable insertion.
On the S75 the boot path now writes the 06/07 pair in one transaction
before starting SIM, audio or charger detection. The RF driver owns 08.
Cable handling only changes the USB bits in 07. The analog effect of
initializing the regulator earlier is unverified.
Keep the BSP's address enable bit and mass storage endpoint layout.
Leave accessory pins as inputs. A [DCA-540 cable](https://pinoutguide.com/CellularPhones-A-N/siemens_dca-540_cable_pinout.shtml)
can ground pins 5, 6 and 7.

If the address is still zero with no SETUP after three quiet seconds,
the S75's one retry samples the connector via Z1501. With the PHY off
and RX and TX still inputs, sample before and after asserting USBHS1.
Wait at least 2 ms after asserting USBHS1 for the second sample.
Then isolate UART and enable the PHY. In `usb: sense`, `passive`
is USB_PHY_CONTROL sampled with the PHY enabled and DRIVE_ENABLE clear.
Compare its bits 3:2 with the subsequent idle sample with drive enabled.
The retry reads PMIC 06, 0D and 0E to compare with the stock boot image.
TX is the UART side of D+ and RX is the UART side of D−. A TX change
from 0 to 1 would be consistent with the pull-up reaching the connector.
The samples depend on Z1501 and the input buffers. They cannot establish
the voltage at the PC. `supply_ok` reports only the PMIC transaction.

On 2026-12-21, traced the owner's S75v52 with emulator 631b8405c5,
`--accessory data-cable --serial USB=<pty> --trace-io USB,GPIO,PMIC,CGU
--trace-time`, then switched IO_CONNECTOR to usb-cable. The stock sets
AC_RX to manual input with ENAQ at A01CDA2C and releases AC_TX to manual
input at the same PC. It sets AC_RTS to input ALT2 at A01CD754 and
drives AC_DCD high at A01CDA68. Phase 4 and DIV2 are selected at
A0234F20 and A0234F30. In order, USB_CLC is 0x100 (A0226354),
SERIAL_EN goes low (A0226360), USB_CFG is 3 (A0226368), USB_CONTROL
is 1 (A022636C) and the device address is zero (A0226374).
The PMIC trace then shows SUPPLY_ENABLE_2 going from 09 to 0B.
FW89 keeps DCD as an input because USB charging alone does not identify
the accessory. It keeps the BSP endpoint setup and address enable bit.

USB_PHY_CONTROL line state and suspend, USB_EVENT_INT_STATUS and the
frame number are from the BSP PMB8876 register definitions at USB offsets
0x2FC, 0x198 and 0x400, respectively. Line encodings are
SE0, J, K and SE1 (bits 3:2). Logs report sampled states, not every edge.


In `usb: configured`, `idle` and `unconfigured detach`, `seen` is a bitmask
of sampled line states in that order. `events` accumulates event flags
and `ep0` counts observations of endpoint-zero OUT/IN indications.
`setup` is the first request type and code in hex, with ffff for none.
`addr` is the raw address register including enable bit 7. A normal
virtual host produces 8006 (GET_DESCRIPTOR) and address register 81.
See the [attachment gap](../emu-gaps/2026-12-21-s75-usb-attachment.md).

## S75 attach path

The [S75 schematic](board-s75.md#sources), sheet 13 (PDF p11), shows
D1094 VREGUSB (P2) feeding VDD_USB and USBHS1 (N3) feeding USB_MODE.
On sheet 15 (p13), USB_MODE drives the 1.5 kΩ pull-up R1530 on TX
(X1504 pin 3, USB_D+ through R1531). RX is USB_D− through R1532.
SERIAL_EN controls Z1501, the serial switch. The pull-up is external
to the USB controller. Resetting USB_CFG alone cannot remove it.

SUPPLY_ENABLE_2 (0x07) bits 0 and 1 are VREGUSB_EN and USBHS1_EN
(`peripheral/pmic/D1094XX.h`). FW89 clears USBHS1 and enables VREGUSB
before the 90 ms disconnect. On the S75 SERIAL_EN goes low before the PHY
is enabled. On other models it goes low after USBHS1 is set.
The stock's USB_MODE signal comes from the PMIC, independently of
USB_CFG. Readback verifies the register value only.

VIC 25 is VIC_USB_IRQ in the PMB8876 BSP header. As in recovery89's
`usb_link_start`, enable it for the control endpoint and bus events.
The handler wakes the worker, which calls `usb_cdc_poll` and can wait
for the SET_ADDRESS status stage with other interrupts enabled.

For full speed the host detects a high D+ before it issues reset.
With the nominal 15 kΩ host pull-down and R1530, an unloaded D+ would
reach about 91% of the pull-up source voltage. See [USB 2.0 §7.1.5.1,
figure 7-20](https://www.alsa-project.org/files/pub/datasheets/usb/usb_20.pdf#page=169).
The PMIC readback gives neither the voltage at N3 nor that at X1504.
The receiver samples in [log 13](../emu-gaps/2026-12-21-s75-usb-attachment.md#log-13-on-53c1aa0e)
cannot distinguish a missing source, loading on the line, a connector
problem or a fault in the way the phone enables this path.

### S75 without a SIM

On 2026-12-22 compared S75v40 and FW89 53c1aa0e debug on separate
copies of the same S75 flash in emulator 631b8405c5. Used `--sim none
--accessory data-cable --serial USB=<pty> --trace-io USB,PMIC,GPIO
--trace-time`. Changed IO_CONNECTOR to usb-cable after boot. Compare
elapsed time from PMIC 07=0B within each trace. Times below are in
seconds on each trace's own clock.

| Operation | S75v40 | FW89 |
| --- | --- | --- |
| Last PMIC 06 write before attach | 0D at 1.499576 | 0D at 6.607204 |
| CFG 3, CONTROL 1, address 0 | 23.548252, A02243CC / D0 / D8 | 25.913985, A00EC214 / A00EC3E2 / A00EC402 |
| PMIC 07 changes from 09 to 0B | 23.548476 | 25.914152 |
| First SETUP bytes 80 06 | 23.658493, A02254E0 / A02254EC | 26.024182, A00EBD48 / A00EBD4E |
| Address 1 | 01 at A022471C | 81 at A00EBF46 |

Both see GET_DESCRIPTOR about 110 ms after USBHS1. FW89 sets address
enable bit 7 at A00EC4DA before asserting USBHS1. The matching no-SIM
traces explain the phone's 06=0D. Bit 4 in 1D is VSIMREGA_EN, on the
SIM rail. Stock also writes 0D=00 and 0E=10 at 0.187659 and 0.187686 s,
matching the retry readback. The handset's CGU_CON2 2100a023 and the
virtual FW89 2000a023 differ in CLK32K_EN (bit 24). Both select phase 4
in bits 15:14. These register values cannot verify the physical clock.
