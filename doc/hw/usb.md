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

`usb: attached` means the controller started. The sector counts follow
host configuration. If configuration stalls, `usb: waiting` reports the
controller generation change, address, PMIC supply and read result,
SERIAL_EN and USB_CFG. In emulator 631b8405c5 an S75 with no USB/IP
host still reports one reset at address zero. Reproduce with
`test/emu/usb_test.py --board s75 --name usb-idle --no-host`.
After three quiet seconds the phone retries once. The ordinary test
without `--no-host` exercises enumeration, disk I/O, eject and reconnect.
