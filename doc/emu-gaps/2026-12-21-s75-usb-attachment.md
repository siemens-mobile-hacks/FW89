# S75 can reach USB configuration in the emulator without reproducing the handset's missing attach

- Phone: S75, HWID 400
- Emulator: /workspace/pmb887x-emu-latest, 631b8405c5, build/pmb887x-emu, QEMU ea7781bb72
- Found by: S75 USB storage investigation, FW89 3a1859e7
- Status: open, hardware discrepancy. The cause on the phone is unknown.

## What happens

On 2026-12-21 at 21:14:34 the owner's S75 detected USB power on a
DCA-540-type cable. The PC reported no plug event. After three seconds
the handset had zero controller resets, address zero, SUPPLY_ENABLE_2
0x0B, SERIAL_EN 0x500 and USB_CFG 3. The cable was removed about 120 ms
after retry started. This does not establish whether a second attempt
would have worked. The same firmware reached address 1 and configured
storage with the virtual serial host. USB/IP could read and write the
disks. A virtual cable without a host produced a reset even at address zero.

With the revised S75 attach order the serial and USB/IP hosts both
sent GET_DESCRIPTOR (setup 8006), reached address 1 and configured
storage. The no-host run matched the handset's zero resets and address
zero before the retry. It sampled J even with no host, no setup packet
(ffff), no endpoint-zero traffic and frame zero. A reset appeared only
after cycling the PHY. The zero-reset observation can therefore be
reproduced by removing the host. It has not been reproduced with a
virtual host connected as in the owner's PC test.

The owner's follow-up photos show SE0 both before and after retry
(`seen=1 phy=0 events=0 ep0=0/0 setup=ffff addr=80 frame=0`). Bit 7
enables the address register, leaving device address zero. These logs
precede the change to the BSP CDC ACM example's clock and attach order.
On 2026-12-22 the revised FW89 in the emulator logged CGU_CON0 2220080b,
GET_DESCRIPTOR and address 1 with the serial host. Without a host it
still sampled J. The model cannot reproduce the sustained SE0 in the photos.

The owner tested 26513841 and stock with the same cable on **different
S75 handsets**, as confirmed on 2026-12-22. A previous report incorrectly
attributed both results to one phone.
Stock enumerated twice at full speed on Linux as Siemens USB Connectivity
(11f5:0004). The pl2303 driver errors followed descriptor reads. FW89
produced no plug event. In the owner's 20261221/11/dmesg.log the ST 0x25
S75 recorded CON0 2220080b, TX 210, SERIAL_EN 500 and SUPPLY_ENABLE_2 0b.
Both idle samples had SE0, no resets, no events and no SETUP. Removal
after 19.448 s showed SE1. The standard virtual S75 has a Dialog 0x85
PMIC. Both parts get the same stock supply writes (pmic.md fact 19).
The cable can carry native USB data. The physical cause of the missing
attach in FW89 remains open.

On dc102626 the owner's 20261221/12/dmesg.log shows two sustained
connections. Both logged `tx=0->0 rx=0->0 supply_ok=1` during retry,
SE0 on both idle samples, zero events and no SETUP. An earlier short
connection ended before the worker finished starting. The last session
ends without a crash report and the next boot reports watchdog-max.
The log does not establish a cause for that reset. The virtual S75
also reports zero on both UART inputs across the PMIC change even
though its PHY reports J. This probe alone cannot verify the pull-up.

### Log 13 on 53c1aa0e

Use the last boot in `20261221/13/dmesg.log`. The times are uptime in
seconds. Moving the supply initialization to boot left the failure intact.

| Uptime | Phone observation |
| --- | --- |
| 24.830 | Charger detects USB power. |
| 25.480 | FW89 requests the pull-up. SERIAL_EN changes from a300 to 500. |
| 28.500 | SE0 only, no reset, no endpoint-zero traffic, no SETUP. Supply 0b, pin 500, CFG 3. |
| 28.640 | Retry reports `tx=0->0 rx=0->0 supply_ok=1 passive=0` and PMIC `06=0d 0d=00 0e=10`. |
| 31.660 | Same SE0, zero resets, events and frames. Address register 80, SETUP ffff. |
| 44.530 | Detach after 19.050 s unconfigured. The instantaneous line sample is SE1. |

`hal/src/usb/usb.c` stops accumulating `seen`, `events` and EP0 counts
at the second idle report. The earlier `seen=1` covers the two sampling
windows only. The change at unplug is compatible with removing host
pull-downs, but SE1 means both inputs read high and cannot establish
a valid full-speed idle. The initial TX value 300 is on the UART side
with SERIAL_EN low. It cannot be used as a D+ measurement.

The retry saw SE0 even with CFG 1 (PHY enabled, DRIVE_ENABLE clear).
The virtual no-host run of this revision reports `passive=5` (J with
suspend) despite the very same UART readings. The strongest evidence
is the combination of no Linux plug event and no sampled J or traffic
in either window. The failure precedes any observed descriptor or disk
request. See the [paired traces](../hw/usb.md#s75-without-a-sim) and
[independent RAM control](../spikes/s75-usb-attachment.md).

### Completed physical RAM control

The [11,584-byte BSP CDC probe](../spikes/s75-usb-attachment.md#first-completed-physical-run)
reproduced powered SE0 and no SETUP on the affected handset while
FW89 was absent. The probe survived the cable changes and replied
over UART. In the virtual no-host run, the same probe reported J
throughout the powered interval. The stock comparison is still on
a different handset.

## What should happen

A host that never detects the pull-up cannot enumerate the device.
A USB charger indication alone does not establish data connectivity.
The emulator should allow reproducing an electrically disconnected data
path with VBUS present and distinguish it from a connected host that
never sends a request. The observed difference does not identify a
specific faulty component or prove a firmware fault.

### Where the model stops

- The S75 board inherits `hwdb/board/include/siemens-sg2-x75.toml`.
  The PMIC's USBHS1 feeds USB_PORT:PULLUP and VREGUSB feeds USB_PORT:POWER. QEMU
  `hw/usb/slave-port.c` binds the reachable bus on VBUS and
  `usb_slave_bus_update` checks controller enable, host, power and pull-up.
- In `qemu/hw/ifx/usb/usb.c`, `usb_bus_update` uses PHY_ENABLE and
  CONTROL.ENABLE. `usb_get_line_state` synthesizes SE0 during host reset
  or with the PHY off, K during remote wake and J otherwise.
  `usb_slave_port_handle_data` in `hw/usb/slave-port.c` is empty.
  These checks cannot validate the electrical level at the connector,
  contention with the serial switch or signal quality at the PC.
  See [S75 connector](../hw/board-s75.md) and [USB traces](../hw/usb.md).

### RAM control and stock comparison, 2026-12-22

The independent RAM CDC probe on the affected S75 returned over UART.
Its UART self-check saw line mask `aaaaaa`. The cable run reported
`power=0000000000001111 lines=888888888888b111 events=8 reset=1
setup=ffff addressed=0 configured=0 detach=1`. Each digit is a sample
window. The final three powered windows contained only SE0. A reset
indication during that transition does not prove the PC saw a device.
Linux saw no 1209:0001. This also occurs without FW89's filesystem,
MSC descriptors, NuttX, or storage worker. The second phone never ran
the control, so it provides no comparison of the two receivers.

Both [stock images from the affected phone](../hw/usb.md#two-stock-backups-of-the-affected-s75)
reached GET_DESCRIPTOR with a virtual host. The default emulator uses
Dialog 85, and none of the PMIC revisions in tools/emu/emu.py offers ST
25. Its host can see an attachment based on enable bits alone. It
cannot validate VDD_USB, the voltage across R1530, the serial switch or
continuity through the real connector. The remaining fault precedes
any observed control request. Changing the disk contents, the Linux
driver or the USB identifiers cannot repair that missing signal.

### Stock negative controls on 631b8405c5

Repeated the [execution trace](../hw/usb.md#s75v47-execution-trace-from-insertion-to-setup)
with the received PMIC ID byte set in guest RAM before decoding. Stock
selected type 3, revision 4 and made the same supply writes. This does
not emulate an ST part. With both decoded IDs, suppressing bit 1 in the
outgoing byte at the first A01F2A4C call after USB insertion kept 07
at 09. The serial host remained present but sent no SETUP. At about
1.5 phone seconds after insertion, F22002FC was 05 (J), the same as
with 07=0B and the host absent. A responding host gave 04 (also J).
All three had CFG 3. Only the last had an address. This demonstrates
that the model can test digital sequencing but cannot establish that
D+ rose through the physical resistor. No model changes were made.

## Minimal reproducer

From FW89 with the build environment and FW89_FULLFLASH_S75 set, run
the tests added during this investigation.

```sh
python tools/fw89.py build --board s75 --debug
python test/emu/usb_test.py --board s75 --no-build --name s75-serial --serial-usb
python test/emu/usb_test.py --board s75 --no-build --name s75-storage
python test/emu/usb_test.py --board s75 --no-build --name s75-idle --no-host
```

The first uses `--serial USB=<pty>` alongside the independent USART0
console. It checks configuration only. FW89 exposes mass storage and
has no CDC modem interface. The second uses USB/IP and performs disk
I/O. The third checks uninterrupted attachment and detach. Compare `usb:` lines in
each run's serial.log with the handset system log.

## Effect on FW89

PC detection on the affected S75 remains unresolved. The other S75
establishes that the cable can carry data. Neither the virtual host
nor the other phone verifies the pull-up path on the affected handset.
