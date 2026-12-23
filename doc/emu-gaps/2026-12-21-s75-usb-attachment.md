# USB attaches in the emulator whatever the connector's lines do

- Phones: s75 (the model is shared by all)
- Status: open, seen in the source of 631b8405c5

## What happens

The virtual USB port attaches on enable bits alone. The PMIC's USBHS1 feeds USB_PORT:PULLUP and
VREGUSB feeds USB_PORT:POWER (`hwdb/board/include/siemens-sg2-x75.toml`), `usb_slave_bus_update`
(`qemu/hw/usb/slave-port.c`) checks controller enable, host, power and pull-up, and
`usb_get_line_state` (`qemu/hw/ifx/usb/usb.c`) gives SE0 only during a host reset or with the PHY
off, K during a remote wake and J otherwise. The connector's other lines (the serial switch, AC_DCD,
a contending UART) don't matter, and with no host attached the model still samples J.

## What should happen

An S75 whose DCD line wasn't driven high before USB detected VBUS and saw only SE0 on both idle
samples, no reset and no SETUP, and the PC reported no plug event; with DCD driven low then high, as
the stock does, it attaches ([../hw/usb.md](../hw/usb.md)). The same firmware without DCD reached
address 1 in the emulator. The model should let a disconnected data path be told from a connected
host that never sends a request.

Two readings that don't help on a phone: the UART-side TX/RX inputs read 0 in the emulator too while
its PHY reports J, and SE1 at the unplug says only that both inputs read high.

## Minimal reproducer

```sh
python tools/fw89.py build --board s75 --debug
python test/emu/usb_test.py --board s75 --no-build --name s75-serial --serial-usb   # reaches configuration
python test/emu/usb_test.py --board s75 --no-build --name s75-storage               # USB/IP, disk I/O
python test/emu/usb_test.py --board s75 --no-build --name s75-idle --no-host        # J, no reset, address 0
```

Leave out the DCD write (a local edit): all three give the same result. The model also has no ST
PMIC (id 0x25, the owner's S75), though both parts get the same stock supply writes
([../hw/pmic.md](../hw/pmic.md) fact 19).

## Effect on FW89

The emulator checks the digital sequence, the descriptors and the storage. It can't check the
pull-up on D+, the serial switch, VDD_USB or the connector; compare the `usb:` lines of a phone's
log with the runs above.
