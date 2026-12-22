# PMB8876 USB mass storage

FW89 uses the device controller and the MSC control endpoint in the MIT
pmb887x-dev BSP at dcbb44a. The reference application is
[recovery89 at 38ac839](https://github.com/siemens-mobile-hacks/recovery89/tree/38ac839bc8bc9965fbfec18f3fa4e3a28a1f1260).

* The recovery application's `emergency_usb` in `recovery/main.c` uses the 96 MHz
  fourth phase, CLK48M divided by two. FW89 already sets that phase to 0x11
  ([clocks](clocks.md)). USB, MMCI and camera CLKOUT2 share its power.
* BSP `lib/usb.c` resets the controller, drives a 90 ms disconnect, sets
  USBHS1 and drives SERIAL_EN low before enabling the PHY. See the EL71
  [switch](board-el71.md) and the S75 [connector](board-s75.md).
  Restore the saved pin configuration and only the USBHS1 bit on detach.
* BSP `lib/usb-cdc-acm.c` with USB_CDC_CONSOLE_ENDPOINTS selects bulk IN 3 and
  OUT 4, slots 4 and 5. The maximum packet is 64 bytes. As in the BSP
  `examples/usb-cdc-acm/main.c`, commit short packets only. A full packet
  drains without COMMIT. Its FIFO-ready indication differs from the
  end-of-transfer indication for a short packet. As in recovery89's
  `usb_link_wait_send`, check the empty flag and the full free byte count
  with READY. Finish CONFIG writes before filling the FIFO, as a host IN
  can change its data toggle immediately. FW89 uses programmed I/O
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

`usb: D+ enabled` means the pull-up was requested and read back. The sector counts follow
host configuration. If configuration stalls, `usb: waiting` reports the
controller generation change, address, PMIC supply and read result,
SERIAL_EN and USB_CFG. In emulator 631b8405c5 an S75 with no USB/IP
host can still report a reset at address zero when the PHY is cycled. Reproduce with
`test/emu/usb_test.py --board s75 --name usb-idle --no-host`.
After three quiet seconds the phone retries once. The ordinary test
without `--no-host` exercises enumeration, disk I/O, eject and reconnect.

### S75 connector order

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
(`peripheral/pmic/D1094XX.h`, BSP dcbb44a). FW89 now disconnects the
pull-up and enables VREGUSB during the 90 ms reset, with SERIAL_EN low.
The stock's USB_MODE signal comes from the PMIC, independently of
USB_CFG. Readback verifies the register value only.

VIC 25 is VIC_USB_IRQ in the PMB8876 BSP header. As in recovery89's
`usb_link_start`, enable it for the control endpoint and bus events.
The handler wakes the worker, which calls `usb_cdc_poll` and can wait
for the SET_ADDRESS status stage with other interrupts enabled.
