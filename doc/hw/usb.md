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
  FW89 additionally establishes the stock detached supply state before
  starting the controller. Restore the saved pin configuration on detach.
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
It then enables the PHY before asserting USBHS1 and checks PMIC readback.
Keep the regulator enabled on removal as in the traces above. Readback
confirms register state only. The 2026-12-20 S75 report showed USB power
and no Linux enumeration. The original register values on that phone
and the effect of the new sequence have yet to be measured.

## Reading the system log

After `usb: D+ enabled`, the worker waits for SET_CONFIGURATION. If still
waiting after three seconds it logs the reset and endpoint-zero activity
observed since attachment, the current device address and SERIAL_EN level.

- `reset=0 setup=0 addr=0 serial=0` means the serial switch is low and
  the controller has seen no host activity. Check the native USB data
  path with the same handset and cable in recovery89.
- `setup=1` means control traffic reached the device. A nonzero address
  means the host assigned one. Neither proves it selected a configuration.
- `usb: host configured` precedes disk handoff and the per-disk logs.

VIC 25 is VIC_USB_IRQ in the PMB8876 BSP header. As in recovery89's
`usb_link_start`, enable it for the control endpoint and bus events.
The handler wakes the worker, which calls `usb_cdc_poll` and can wait
for the SET_ADDRESS status stage with other interrupts enabled.
