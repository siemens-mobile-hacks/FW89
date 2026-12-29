# PMB887x USB: controller, connector and the stock's sequence

The USB device controller, the way each phone's connector switches between serial and USB, what the
stock firmware does when a cable is plugged in, and how to diagnose a phone that doesn't attach.
What FW89 does with it (disks, hand-over, log lines, status per phone) is in [../usb.md](../usb.md).
Addresses are in the S75 stock firmware unless said otherwise. The PMB8875 phones have
[their own section](#sgold-phones).

## Controller

FW89 uses the device controller and the MSC control endpoint in the MIT pmb887x-dev BSP. For disk
access the reference is [recovery89 at
38ac839](https://github.com/siemens-mobile-hacks/recovery89/tree/38ac839bc8bc9965fbfec18f3fa4e3a28a1f1260).
For attachment follow the [CDC ACM
example](https://github.com/siemens-mobile-hacks/pmb887x-dev/blob/6d3f8668b68924247c8606a6d00012020f94764d/examples/usb-cdc-acm/main.c).
The example and its USB library sources match FW89's BSP at 8c288420.

* `usb_clk48m_enable` selects PLL (7, 1), phase 4 (4, 2) and CLK48M DIV1.
  FW89 keeps the stock's ratio (3, 0) from [boot](clocks.md): the same 104 MHz.
  During USB, phase 4 is 104 MHz × 12 / 26 = 48 MHz (CGU_CON0 0x2220080B)
  except on the S75, where stock takes 96 MHz divided by two.
  The [card clock](mmci.md) and camera CLKOUT2 share that phase.
* BSP
  [lib/usb.c](https://github.com/siemens-mobile-hacks/pmb887x-dev/blob/6d3f8668b68924247c8606a6d00012020f94764d/lib/usb.c)
  pulses SCU_RST_REQ.USB, sets USB_CLC to 0x100, disables USB_CONTROL and sets only DRIVE_ENABLE for
  90 ms, enables the controller, and asserts USBHS1 before it drives SERIAL_EN low. FW89 uses the
  stock's [order](#connector-order) instead, on every phone. See the EL71 [switch](board-el71.md)
  and the S75 [connector](board-s75.md). All phones restore the saved connector settings on detach.
* Use the BSP's `usb_msc_start` for the mass storage descriptors and the
  shared control path in `lib/usb-cdc-acm.c`. The default bulk endpoints
  are IN 1 and OUT 2 (slots 2 and 3). With both functions enabled, FW89 uses
  IN 3 and OUT 4 for ADB, with 64-byte FIFOs at offsets 0x10 and 0x18 in the
  controller's FIFO units. EP0 uses a 64-byte FIFO and advertises a 64-byte
  packet so the composite configuration fits in one reply. See [ADB](../adb.md#usb).
  Read each slot's byte count and
  commit only short packets. A full IN packet drains when the slot has
  64 bytes free again. Finish CONFIG writes before filling the FIFO, as a
  host IN can change its data toggle immediately. FW89 uses programmed I/O
  because channel 2, used for USB DMA in recovery89, serves the display.

* ADB OUT wakes the USB worker on both packet sizes. The BSP's
  `unit/usb/irq.c` shows that a full 64-byte packet sets READY, which
  reaches GLOBAL_INT_STATUS bit 6. A short packet, including a 24-byte
  ADB acknowledgment, sets DONE, which reaches EVENT_INT_STATUS bit 6
  and the global event bit. Enable these only on endpoint 2 for ADB
  alone or 4 for the composite device. The worker clears the summary
  bits in poll_device and the endpoint bits when draining the FIFO.
  The 10 ms timeout still covers local pipe activity and cable changes.

## Suspend and resume

A bus idle for 3 ms is suspended: a PC goes to sleep, or lets a port rest. The EL71's stock
(`usb_hw_hisr_dispatch` A053B464, `usb_hal_dispatch_event` A04C9D40, `usb_handle_bus_event` A0CCCA10):

1. USB_EVENT_INT_ENABLE is E8 until the first bus reset, then EA: suspend (bit 1) is only watched
   from there on. Before it an idle line with the pull-up on reads as suspended.
2. On suspend the mask becomes D8 (resume, bit 4, in place of suspend and SETUP), and USB_CFG's two
   low bits are cleared and set, twice, back to back. The upper layers are told; address,
   configuration and endpoints stay.
3. On resume the mask is C9, then EA again, and the upper layers go back to "configured".

FW89 does this in `poll_device()` (`hal/src/usb/usb.c`), which replaces the bsp's `usb_cdc_poll()`, with
SETUP left on and ADB OUT interrupts restored on resume. The transceiver off for 2.5 µs or more
would read as a bus reset (the emulator's model of the controller), so the two pulses run with
interrupts off. In the emulator a bus only suspends without a host; the sequence is checked on
simulated registers (`hal.test_usb_bus_<board>`).

## Stock supply traces

From copies of the stock images run with
`tools/emu/emu.py start NAME --device siemens-MODEL --flash COPY --accessory usb-cable
--trace-io PMIC --trace-time`, then with IO_CONNECTOR's accessory changed to none.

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
After three quiet seconds phones other than the S75 retry once. The stock keeps the pull-up; FW89's
second try dates from the time before it had the stock's order, and stays until a phone has shown that
it is of no use.

`usb: history` follows `configured` and `unconfigured detach`. It lists the
line's changes as milliseconds since the pull-up request and the new state
(the first eight; `changes` counts all), the first reset and SETUP seen (-1
for none) and register 07 read before the supply is switched off. The first
entry is the line before the request. Sampling is continuous for 2 ms after
it, then at least every 10 ms until configuration or detach. The emulator gives
`0:J 100:SE0 110:J changes=3 reset=100 setup=110` with a host and
`0:J changes=1 reset=-1 setup=-1` without one.

In `usb: configured`, `idle` and `unconfigured detach`, `seen` is a bitmask
of sampled line states (1 SE0, 2 J, 4 K, 8 SE1), while `line` is a fresh
reading. `events` accumulates event flags and `ep0` counts observations of
endpoint-zero OUT/IN indications. `setup` is the first request type and code
in hex, with ffff for none. `addr` is the raw address register including enable
bit 7. A normal virtual host produces 8006 (GET_DESCRIPTOR) and address
register 81. These are sampled states, not every edge.

USB_PHY_CONTROL line state and suspend, USB_EVENT_INT_STATUS and the
frame number are at USB offsets 0x2FC, 0x198 and 0x400 (BSP register
definitions). The line state is bits 3:2: SE0, J, K, SE1.

### Where an attachment stops

`tools/ramboot/s75-usb/observe.py` shows the PC's side on a direct xHCI root port
([README](../../tools/ramboot/s75-usb/README.md)).

| Seen on the PC's port | Look at |
|---|---|
| no change, or a connect without a lasting connected state | D+ isn't held high: the pull-up path ([S75 attach path](#s75-attach-path)), the connector, the cable. A short change can also be serial idle during the hand-over. Linux wants 100 ms of stable connection |
| connected, reset, then lost | D+ at the end of the reset; repeated changes of SERIAL_EN, VDD_USB or USB_MODE; a restart of the phone |
| reset done, no USB identity | the first GET_DESCRIPTOR: if `setup` stays ffff, follow R1531/R1532, W11 and the PHY clock; if it is 8006, the endpoint-zero answer and SET_ADDRESS |
| `1209:0001` | attached. The CDC probe has the same ID, so check the product name and the disks |

With the nominal 15 kΩ load of a host, D+ at idle should be about 0.91 of the pull-up's source
(about 2.8 V from 3.1 V; computed, never measured). VDD_USB missing points to the regulator; VDD_USB
present and USB_MODE low with 07=0B to the switch output or its load; the source high and D+ low at
R1530 to an open pull-up path or too much load. Only observe: don't bridge R1530 or force the data
pins.

**The owner's S75 before FW89 drove DCD:** with 07=0B read back and power present, every sample was
SE0, with one reset event and no SETUP, both in FW89 and in a RAM program that runs only the bsp's
CDC example. The PC once saw a connection of 639 µs with speed code 2. With the cable out the line
read J. Since FW89 follows the stock's DCD sequence ([below](#the-stocks-cable-driver-and-dcd)) the
phone enumerates at full speed.

### Connector order

The EL71's stock has the S75's order (`usb_hw_start_controller` A053B76C, then `usb_hal_set_connect`
A04CA308): SCU_RST_REQ.USB set and cleared, USB_CLC 0x100, SERIAL_EN 0x500, USB_CFG 3, USB_CONTROL 1,
address 0, the FIFOs and endpoint zero, and USBHS1 last. The serial switch is open before the pull-up
is on, so D+ never pulls at the UART's lines. No release of the UART's pins and no DCD level were
found there. FW89 does the same on the EL71, E71 and S68.

S75v40, with a USB cable at boot and on a change from data-cable to usb-cable. At boot A01CBADC
drives SERIAL_EN high (0x700). On insertion A01CBEC4 parks AC_CTS, AC_DCD, AC_RTS and AC_RX at
0x8100 and AC_TX at 0x100. During hot plug this ends at 8.376823 s. A01CBBEC sets AC_RTS to 0x003
and AC_DCD to 0x500, then A01CBF00 sets AC_DCD to 0x700. The controller sequence starts at 8.446137
s, about 69 ms after releasing TX. With the cable at boot the gap is about 968 ms.

| Order | S75v40 write | PC |
| --- | --- | --- |
| 1 | SCU_RST_REQ.USB set then clear | A02243A0, A02243AC |
| 2 | USB_CLC = 0x100 | A02243B8 |
| 3 | SERIAL_EN = 0x500 | A02243C4 |
| 4 | USB_CFG = 3, USB_CONTROL = 1 | A02243CC, A02243D0 |
| 5 | USB_DEVICE_ADDRESS = 0, then FIFO setup | A02243D8, A02243EC, A0224400 |
| 6 | SUPPLY_ENABLE_2 = 0x0B | PMIC trace, 8.446362 s |

FW89 parks RX and TX before attachment so console traffic
cannot drive D+ through Z1501. The S75 then isolates the UART, enables
the PHY and controller, prepares endpoint zero and asserts USBHS1 last.
The v40 boot trace with `--trace-io I2C,PMIC --trace-time` shows an
auto-incrementing supply write. At 0.187548 s A025DBA0 programs five
bytes and A025D408 sends 0x090D0662, i.e. address 0x31 for write,
register 06, then 0D and 09. Register 08 gets 00 (RF off) in the same
transaction. The stock changes 06 to 1D later. At USB attach the same
PCs send three bytes, 62 07 0B. The UART and USB timing is in the
separate controller trace above.

On the S75 FW89's boot path writes the 06/07 pair in one transaction before starting SIM, audio or
charger detection. The RF driver owns 08. Cable handling only changes the USB bits in 07. The analog
effect of initializing the regulator this early is unverified. Keep the BSP's address enable bit and
mass storage endpoint layout. Leave accessory pins as inputs, except DCD during USB. A [DCA-540
cable](https://pinoutguide.com/CellularPhones-A-N/siemens_dca-540_cable_pinout.shtml) can ground
pins 5, 6 and 7. The stock does drive DCD, see [its cable driver](#the-stocks-cable-driver-and-dcd).

After 3 s without a request from the PC, FW89 logs `usb: idle` and `usb: waiting` and, except on the
S75, takes the pull-up away for 90 ms and attaches once more (`usb: retry attach`). `supply` in
`usb: waiting` is what the PMIC register reads back. It doesn't establish the voltage at the PC.

S75v52 in emulator 631b8405c5,
`--accessory data-cable --serial USB=<pty> --trace-io USB,GPIO,PMIC,CGU --trace-time`, then
IO_CONNECTOR switched to usb-cable: the stock sets AC_RX to manual input with ENAQ at A01CDA2C and
releases AC_TX to manual input at the same PC. It sets AC_RTS to input ALT2 at A01CD754 and drives
AC_DCD high at A01CDA68. Phase 4 and DIV2 are selected at A0234F20 and A0234F30. In order, USB_CLC
is 0x100 (A0226354), SERIAL_EN goes low (A0226360), USB_CFG is 3 (A0226368), USB_CONTROL is 1
(A022636C) and the device address is zero (A0226374). The PMIC trace then shows SUPPLY_ENABLE_2
going from 09 to 0B. FW89 drives DCD the same way once the connector shows code 77. It keeps the BSP
endpoint setup and address enable bit.

See the [attachment gap](../emu-gaps/2026-12-21-s75-usb-attachment.md) for what the emulator doesn't
model.

## SGOLD phones

The S66 data abort at A092C776 in the tested FW89 image was a read from F45000B4
in the clock diagnostic in `usb_start`, just after the host detected the device. Omit
CGU_CON3 from this diagnostic. USART0 selects the serial path at boot (GPIO53 high,
0700), so the switch has that state again when USB restores the saved pins. The emulator
checks the writes. Its virtual serial port can still pass traffic with the switch open.

The PMB8875 has the PMB8876's controller at the same address (F2200000, interrupt 25, clock CLK48M). Its
USB_CFG has no DRIVE_ENABLE: the bit reads 0 and the device always drives K. The connector is the S75's.
GPIO 53 (T_OUT10) is the switch, low for USB, D1094 07 bit 1 (USBHS1) is the pull-up, and IRQ_STATUS_2 bit 4 says
that a PC's supply is there. FW89 therefore uses its SGOLD2 driver with the values below, on all 16 phones.

**1. The cable.** The stocks read AC_RTS, AC_DCD, AC_CTS and AC_RX with AC_TX high, 100 ms after a line changed and
once more 10 ms later (`acc_detection_read_line_code`: CX75v25 A0BA6064, S66v34 A0C8A0CC, S65v58 A12DB890).
Code 77, all four low, is the USB cable (type 7); AC_TX isn't taken low to ask, as on the S75. The table is
the same bytes in C65v56 (A11D5574), CX65v50, CX70v56, M65v58, S65v58 (A12DB6FC), SK65v50 (A0A6FF64), SL65v53 and SP65,
and in a second form in C72v22, C75v24, CF75v23, CX75v13 and v25 (A0BA5EC4), M75v12 and v25 and ME75v22, with the same
code for this cable. S66v34 has it compiled as code (A0C89F38).

**2. Attaching.** Every write of the connector, clock, controller and PMIC in order:

| Write | S66v34 PC | CX75v25 PC |
| --- | --- | --- |
| AC_RTS, AC_DCD, AC_CTS, AC_RX = 100, AC_TX = 700 | A100A2CC | A0A93C34 |
| AC_RTS = 003, AC_DCD = 500, then 700 | A100A308 | A0A93C70 |
| CGU_CON0 bits 31:24 = 22 | A082DA8C | A02108F4 |
| CGU_OSC phase 4 power, then no bypass | A082DA94, A082DA9C | A02108FC, A0210904 |
| CGU_CON2 CLK48M = phase 4, 6 µs later | A082DB18 | A02109C4 |
| SCU_RST_REQ.USB set, cleared | A1153224, A1153230 | A0AD29B0, A0AD29BC |
| USB_CLC = 100 | A115323C | A0AD29C8 |
| GPIO 53 = 500 | A1153248 | A0AD29D4 |
| USB_CFG = 1, USB_CONTROL = 1, address 0 | A115324C to A1153258 | A0AD29D8 to A0AD29E4 |
| FIFOs, endpoint 0, event interrupts E8, global E6 | A1152BAC, A1152C0C | A0AD2338, A0AD2398 |
| USB_DEVICE_ADDRESS = 80 | A1153AC8 | A0AD3254 |
| 07 \|= 02 | `usb_hal_set_connect` A0B1F878 | A0812B80 |

104 MHz × 12 / (4 × 6 + 2) is 48 MHz. DCD goes high 65 µs before the switch opens and 167 µs before the
pull-up. A cable plugged in at the idle screen goes through all of it in 0.7 ms; one that is in at the
start waits with DCD low, 67 to 166 ms and on the CX75 2.9 s.

**3. Detaching.** RTS and DCD = 100; the controller's interrupts off and acknowledged, address 0, events 04 and
global 20 enabled (it waits for a cable), GPIO 53 = 700, RX and TX back to their idle levels, then USBHS1 off
(`usb_hw_enter_cable_detect_mode`, S66v34 A11532EC). `usb_hw_power_down` (A11533D4) stops the clock.

| Phone, version | Same as | How |
| --- | --- | --- |
| S66 v34, CX75 v25 | each other | recorded, cable in at the idle screen and at the start |
| S65 v58, SP65, CX65 v50, CX70 v56, C65 v56, SL65 v53, C72 v22, C75 v24, CF75 v23, ME75 v22, CX75 v13 | the S66 | recorded, cable in at the start: the same writes |
| M65 v58, SK65 v50 | S65 v58 | the driver's code compared (M65 A1278464, SK65 A09E5BF0): the same instructions |
| M75 v25 | CX75 v25 | the driver's code compared (M75 A0AD1F34): the same instructions |
| C6V | the S66 | no dump; its board file has the same pins |

The recordings can be repeated with [`tools/re/sgold_usb_trace.py`](../../tools/re/sgold_usb_trace.py), which checks
a stock's and FW89's traces for the same order. Not recorded are the M65 and M75, which don't start in the emulator, and
the SK65, which has no connector there. With a cable in at the start their bootcore waits for a PC (M65, M75).
**Not proven:** on the M65, M75 and SK65 that the lines read code 77 with a real cable and that the clock comes up,
taken from the S65 and CX75; everything on the C6V, taken from the S66.

FW89 differs on purpose:

- It waits 5 ms between the steps with the pins and 200 ms with the code unchanged before them, as on
  the S75: a character on the serial line can look like the cable.
- With disks alone, the initial event and global masks are 28 and 26. ADB adds bit 6 to each.
- Before attaching it writes USBHS1 off once more, and it detaches in the opposite order: the pull-up
  first, then the controller, the clock and the pins, so nothing drives D+ while a PC looks.
- The controller isn't left waiting for a cable. The PMIC's interrupt reports the next one.

## S75 attach path

The [S75 schematic](board-s75.md#sources), sheet 13 (PDF p11), shows
D1094 VREGUSB (P2) feeding VDD_USB and USBHS1 (N3) feeding USB_MODE.
On sheet 15 (p13), USB_MODE drives the 1.5 kΩ pull-up R1530 on TX
(X1504 pin 3, USB_D+ through R1531). RX is USB_D− through R1532.
SERIAL_EN controls Z1501, the serial switch. The pull-up is external
to the USB controller. Resetting USB_CFG alone cannot remove it.

SUPPLY_ENABLE_2 (0x07) bits 0 and 1 are VREGUSB_EN and USBHS1_EN
(`peripheral/pmic/D1094XX.h`). FW89 clears USBHS1 and enables VREGUSB
before handover. SERIAL_EN goes low before the PHY is enabled.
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

On the X75 Minos B2 revision 8 drawing, PDF p8 shows native USB
on SGOLD2 balls U11 (D+) and V11 (D−). UART TX and RX are separate
balls G4 and G1. A working UART therefore only checks part of the
route through the connector. PDF p9 shows VDDP_USB on W11, with
47 nF C1122 on VDD_USB. The p11 label XG1302 is a debug option,
so its presence on a production board cannot be assumed. The p30
placement drawing shows R1530 between X1504 and R1531/R1532, beside
Z1501 at the pin 1 end of the connector. The placement outline does
not identify which end of R1530 is USB_MODE or prove the fitted parts
on either handset.

### S75 without a SIM

S75v40 and FW89 (53c1aa0e, debug) on copies of the same S75 flash in emulator
631b8405c5, with `--sim none --accessory data-cable --serial USB=<pty> --trace-io
USB,PMIC,GPIO --trace-time` and IO_CONNECTOR changed to usb-cable after boot.
Compare elapsed time from PMIC 07=0B within each trace: times are in seconds
on each trace's own clock.

| Operation | S75v40 | FW89 |
| --- | --- | --- |
| Last PMIC 06 write before attach | 0D at 1.499576 | 0D at 6.607204 |
| CFG 3, CONTROL 1, address 0 | 23.548252, A02243CC / D0 / D8 | 25.913985, A00EC214 / A00EC3E2 / A00EC402 |
| PMIC 07 changes from 09 to 0B | 23.548476 | 25.914152 |
| First SETUP bytes 80 06 | 23.658493, A02254E0 / A02254EC | 26.024182, A00EBD48 / A00EBD4E |
| Address 1 | 01 at A022471C | 81 at A00EBF46 |

Both see GET_DESCRIPTOR about 110 ms after USBHS1. FW89 sets address enable bit 7 at A00EC4DA before
asserting USBHS1. The matching no-SIM traces explain the phone's 06=0D. Bit 4 in 1D is VSIMREGA_EN,
on the SIM rail. Stock also writes 0D=00 and 0E=10 at 0.187659 and 0.187686 s. The handset's
CGU_CON2 2100a023 and the virtual FW89 2000a023 differ in CLK32K_EN (bit 24). Both select phase 4 in
bits 15:14. These register values cannot verify the physical clock.

### Two stock backups of the affected S75

The owner's S75, its backups of May 2009 and August 2010, in emulator
631b8405c5 with `--sim none --accessory none --serial USB=<pty> --trace-io
USB,PMIC,GPIO,CGU,SCU --trace-time`; the cable inserted after 14 phone seconds.
These are execution traces of the handset's software on the emulator's board and
PMIC.

| Operation on first insertion | May PC | August PC |
| --- | --- | --- |
| Read CTS, DCD, RTS and RX, all low with this accessory | A01CBF18 | A01CD9EC |
| TX 8700 then 0700, RX sampled again after 200 ms, all four after another 10 ms | A01CBDCC, A01CBDD8 | A01CD8A0, A01CD8AC |
| Park CTS, DCD, RTS, RX at 8100 in order, then TX at 0100 | A01CBEC4 | A01CD998 |
| About 5 ms later RTS input ALT2, DCD 0500 then 0700 | A01CBBEC, A01CBF00 | A01CD6C0, A01CD9D4 |
| Power phase 4, select phase 4, CLK48M DIV2 | A023324C, A0232F74, A0232F84 | A023504C, A0234D74, A0234D84 |
| Pulse USB reset, CLC 0100, SERIAL_EN 0500 | A02243A0/AC/B8/C4 | A0226190/9C/A8/B4 |
| CFG 3, CONTROL 1, address 0 | A02243CC/D0/D8 | A02261BC/C0/C8 |
| First descriptor request, then address 1 | A02254E0, A022471C | A02272D0, A022650C |

TX spent 211.436 and 211.898 ms high before release. The gap from
release to PMIC 07=0B was 5.64 and 8.38 ms. Both runs used phase 4
K1=2, K2=1 (CGU_CON0 1120080B). Both saw the first SETUP about 110 ms
after the PMIC write. With no virtual host, August set 07=0B at 14.714 s
and kept the switch isolated and the pull-up on until cable removal at
22.044 s (SERIAL_EN high at A0226344). There was no timed disconnect.
The later mode change on a responding host belongs to Siemens Connectivity.
FW89 stays in mass storage mode.

The TX interval precedes USB and is part of accessory identification.
It cannot supply the idle bias after Z1501 is isolated. A host driving reset can
oppose a push-pull output. FW89 leaves D+ bias to R1530.

### S75v47 connection control

Entry points named in the S75v47 Ghidra project, checked against the August
trace's PCs.

* `acc_phy_read_connector_line` (A01C9E94) selects GPIO resources
  94, 96, 97 and 95 for CTS, RX, RTS and DCD respectively. The GPIO
  read at A01CD9EC and its return addresses A01C9EC4, A01C9EE0,
  A01C9EF8 and A01C9F10 identify the pins in the trace.
  `acc_phy_sample_connector_code` (A032C5FC) packs four line states.
  The USB path samples at A032C9F8, configures TX via A032CA40 and
  samples again at A032CBA0. The extra sample at A032CC5C and combination
  at A032CC6C belong to a different branch. See the execution trace below.
  There is no corresponding TX drive in the USB connection routine.
* Message 1A50 at A0324528 requests `acc_phy_set_dcd_level`
  (A03789EC). It checks ownership and the previous level before
  calling gpio_resource_set_level for resource 90 at A0378A58.
  The trace identifies DCD at A01CD9D4. See
  [the cable driver](#the-stocks-cable-driver-and-dcd).
* A01C5FB4 starts the controller at A0226058.
  `usb_device_set_connected` (A0D00180) requests disconnect at
  A0D00196 or connect at A0D001A8 through A0D1E284 and the A0FCBB74
  veneer. `usb_hal_set_connect` (A01C61E0) checks that the controller
  is running. A02270D8 has no PHY write. A01C621C and A01C6274
  call PASIC_SetVoltage (A01F20DC) with selector 11 hex and value
  0B or 00. The value is interpreted as a boolean.
* The selector table at A01F2180 and A01F2184 separates VREGUSB
  (10 hex, bit 0, A01F29B0–A01F29EC) from USBHS1 (11 hex, bit 1,
  A01F2A10–A01F2A4C). Each changes one bit of the shadow at 07 and
  sends one byte through pasic_transfer (A0262060). Neither selects
  by vendor or revision. The part-specific branch at A01F2A5C is
  selector 12 hex, VLPREG. See [PMIC fact 31](pmic.md).

FW89's scheduler rounds the 5 ms RTS delay up to whole ticks. BSP bit 7 of USB_DEVICE_ADDRESS
remains set in FW89. Stock writes only the address at A022650C.

### S75 UART handover

Two things the hand-over must get right, both reproducible in the emulator:

* USB power alone doesn't mean a USB cable: with a serial adapter present AC_RX
  reads high, and SERIAL_EN must stay up. The virtual serial backend answers even
  when the pin is disconnected, so the test checks the actual switch writes.
* A user can change directly from a serial to a USB cable, without two successive
  samples of an empty connector. An open OBEX session must end then, or the parser
  goes on waiting for packets and doesn't answer AT.

FW89 leaves SERIAL_EN in its previous UART configuration until USB
handover. On S75 an idle serial adapter drives RX high. Native USB
has D− low before attachment ([accessory codes](accessory.md), S75v47
A01C9EE0, A032CB64). On the EL71 USB shares RTS and CTS instead
([fact 57](board-el71.md)), and the [cable check](accessory.md) (fact 12) is another.
When taking the connector, signal
the OBEX reader to close the old session, discard partial input and
restore the startup baud. `test/emu/usb_test.py --board s75 --name
usb-uart --uart-swap` checks the pin sequence and reconnects FlexMem.

The [S75 service
manual](https://firmware.center/firmware/Siemens/S75%20%28Minos%29/Service%20Docs/TD_Repair_L2.5_S75_R1.0.pdf)
lists the switch on the 2.65 V REG 3 supply and VDD_USB on the 3.1 V USB regulator. Both backup
traces and FW89 set PMIC 09=FF (VREG3 bit 7) and 07=09 before 07=0B. The BSP field rename at
fdc0f7d5 retains the same bit 1 write at attachment. No physical voltage measurement is available.

### S75v47 execution trace from insertion to SETUP

The S75v47 Ghidra project against execution breakpoints on a copy of the
August 2010 backup: emulator 631b8405c5, no SIM, no card, no accessory at boot, a
virtual USB serial host, the same five trace channels as above, IO_CONNECTOR
changed at 14 phone seconds. The FW89 runs are 4cb64ba2. Times are virtual.

**Identification.** A0262128–A0262144 in pasic_transfer builds the
I²C request to address 31 hex with callback A02614FC
(`pasic_i2c_transfer_complete`). A025FB50 dispatches through the callback
slot. A0261918 reads the ID at [r7] = A8D208D8. A026191C masks with 87
hex. A0261968–A026197C store type and revision at A8D20964 / A8D20968.
With the received byte in VM RAM changed from 85 to 25 before the read, the
stock decodes type 3, revision 4 (A026197C). This exercises software selection
only: all runs have the same Dialog peripheral model and board.

**Cable recognition.** A032D044 registers A032C660
(`acc_phy_connector_state_machine`). A032C60C–A032C654 pack CTS low
as bit 0, DCD low as bit 1, RTS low as bit 2, and RX high or a latched
flag at offset 21 hex as bit 3. This mapping comes from the pin read
LRs above. A032C9FC sees 7 on USB. After the TX interval, A032CB64
checks RX, A032CBA0 samples again, A032CBA8 duplicates **that one
nibble**, and A032CBB8 calls A032C460
(`acc_phy_classify_connector_code`). A032CBBC tests its result for
0A or 09. Those types take A032CBCC–A032CBE8. The others can take
the later path at A032CC5C. Values below are hex.

| IO_CONNECTOR | RX at A032CB68 | A032CBBC input → result | A032CC78 input → result | PMIC 07 on attach |
|---|---|---|---|---|
| usb-cable | 0 | 77 → 09 | skipped | 0B |
| data-cable | 1 | FF → 13 | FF → 13 | stays 09 |
| desktop-charger | 0 | 44 → 0B | 64 → 0C | stays 09 |

These are the emulator's accessory codes. Its desktop charger and UART
profiles do not assert VBUS. A low RX alone cannot identify a native
cable. FW89 also requires USB power.

**Holding the inputs steady.** Repeated the stock 25-ID run above with
usb-cable and the same virtual host throughout the insertion. At A01CD9F0
after the GPIO load at A01CD9EC, changed only R0 bit 9 on each read
returning to A01C9EC4 (CTS), A01C9F10 (DCD), A01C9EF8 (RTS) or
A01C9EE0 (RX). This tests the stock decision with power present. It
cannot establish the electrical levels on a physical handset.

| Inputs held high (others low) | A032CBBC input → result | 07=0B at A01F2A4C and host SETUP |
|---|---|---|
| none | 77 → 09 | yes, then address 1 |
| CTS | 66 → 0A | no |
| DCD | 55 → 0B | no |
| RTS | 33 → 13 | no |
| RX | FF → 06 | no |
| CTS and DCD | 44 → 0B | no |
| CTS, DCD and RTS | did not reach A032CBBC | no |

For 66 and 55 the debugger hit A032CBBC repeatedly (21 and 19 times
respectively before stopping those runs). In separate runs substituting
6 or 5 only on the initial packed samples at A032C9FC and A032CBA4,
stock later accepted 7 and attached without another power edge.

**Cable change with continuous power.** A swap from a powered serial adapter to a USB cable gives no
new charger edge. While power is present on S75, keep looking for the four low inputs of code 77
without changing TX or DCD. Require a quiet UART and stable inputs across 200 ms, based on the delay
before A032CB64. This check is passive. A single high sample can defer attachment without losing the
insertion. Only apply this test before switching away from UART.

**Device open and close.** The following calls were observed on the
USB path, including indirect targets verified in the debugger.

| PC | Evidence |
|---|---|
| A0D1F964–A0D1F96A, A0D1BF62 | USB_PROCESS dispatches F5 hex to `usb_process_mode_event`. A0D1C168 calls A0D0035A with 1. The branch at A0D00364 enters A0D002A4. |
| A0D002A4, A0CFFFB8, A0CFFF44 | `usb_device_open_and_connect` obtains the configuration at A0D002A6. A0D002B4 calls `usb_device_allocate`, which reserves one device slot and calls `usb_device_initialize`. |
| A0CFFF86, A0D1E2AC | `usb_device_hal_open` calls the A0FCBB9C veneer at A0D1E2B4. A01C5FB4 calls A0226058 before the device is connected. |
| A0D002C0, A0D00180, A01C61E0 | Connect with argument 1. A01C621C requests selector 11 hex with value 0B. At A01F2A4C the arguments are write, register 07, A8D208DF containing 0B, length 1. |
| A0225B04, A02272CC, A022650C | The interrupt dispatcher calls the SETUP reader. The first request starts 80 06. The subsequent address write is 01. |
| A0D1C102, A0D00362, A0D00288 | On removal the callback gets 2. `usb_device_disconnect_and_close` disconnects and clears the device handle. A01C6274 requests 11 hex with value zero. A01F2A4C transfers 09. A0226344 restores SERIAL_EN to 0700. |

**Timing relative to the first PMIC 07=0B transfer**, in milliseconds.
Reset is the controller event acknowledgement, SETUP is the first read
of byte zero, and address is the first write with low seven bits equal
to one. The host determines the reset and descriptor timing.

| Software / decoded ID | TX input | SERIAL_EN low | Reset | SETUP | Address |
|---|---:|---:|---:|---:|---:|
| Stock / 85 | −9.521 | −0.224 | 100.002 | 110.016 | 113.095 |
| Stock / 25 | −10.828 | −0.224 | 100.002 | 110.015 | 113.044 |
| FW89 / 85 | −20.506 | −0.167 | 100.017 | 110.037 | 110.278 |
| FW89 / 25 | −20.711 | −0.167 | 100.017 | 110.030 | 110.278 |

Both use CLC 0100, CFG 3, CONTROL 1 and endpoint mask 01 before
pull-up (stock A02261A8–A0226204). Stock leaves address 00 and
enables events E8 and global interrupts E6 at A0225A08 and A0225A68.
BSP control code writes 80 and enables 28 and 26.
Both masks include RESET and SETUP, EP0 OUT, EP0 IN and EVENT.
The packet handling differences matter after the bus starts. No
S75 trace here shows a vendor-specific extra supply or switch operation.

CGU_OSC 00031111 (A023504C) uses 26 × 4 / 1 MHz and FW89 01071717
uses 26 × 8 / 2 MHz. FW89 also powers phases 1 and 2. Both PLL settings
give 104 MHz. At A0234D74 and A0234D84 stock selects phase 4 (CON2
bits 15:14 = 2) and divides it by two (CON3 bits 25:24 = 1).
CON0 bits 31:24 = 11 hex select 104 × 12 / (2 × 6 + 1) = 96 MHz.
Both paths request 48 MHz. This does not measure frequency or jitter.

Run `python3 tools/re/s75_usb_trace.py TRACE.log ...` on timed
USB,PMIC,GPIO,CGU,SCU traces starting at boot with the first insertion
at idle. It checks the shared register fields, ordering, reset
acknowledgement (stock A0225AD0), GET_DESCRIPTOR and assigned address.
It reports the earliest missing step and exits nonzero if a trace
fails. It expects the S75 stock clock profile and the emulator's USB
serial host. The separate BSP CDC example uses a different divider.

**Controls.** At the first connect transfer A01F2A4C, replacing the
outgoing 0B in VM RAM with 09 suppressed all SETUP traffic despite
a host. Removing the host and allowing 0B did the same. In each case
a debugger sample about 1.5 s after insertion read CFG 3, PHY 05
(J), address 0. A responding host gave 3, 04 (J), 1. See the
[model boundary](../emu-gaps/2026-12-21-s75-usb-attachment.md).

### The stock's cable driver and DCD

Of every PMIC, GPIO, SCU, CGU and USB register the S75v40 and v47 write before
the first 07=0B (leaving out display, camera, audio, Bluetooth, RF and USB
endpoints), two are neither in the bsp's example nor needed on other phones.

- PMIC 58 = 02 (OUTPORT). On the S75 it only reaches SW_TP1342.
- **AC_DCD = 0500, then 0700**, i.e. driven low and then high. The second
  write comes 54 µs (v47) and 47 µs (v40) before SERIAL_EN goes low.

In S75v47 the high level comes from the USB cable's own driver. The process
table entry holding FUN_A0324444 (pointer at A043611C) has the name
`WAS_USBCableController` at A0436128. The function answers message 1A56
with the string `DCA-540` (A03247E0). Its case for 1A50 only calls
`acc_phy_set_dcd_level(1)`. DCD is an input again on removal (A01CD998).

The same holds on both backups of the owner's phone (May 2009 and August
2010). All saved stock S75 traces that switch to USB drive DCD first, with
PMIC ID 85 or 25, with and without a PC. A start with the cable connected does the
same, but 0700 comes 174 ms (2009) and 166 ms (2010) before SERIAL_EN. The
sender at A02B7CB0–A02B7CCC posts 1A50 whenever the cable driver's link opens.
It checks only that the driver's process exists, not a pin level or a PC. The
owner's phone logs RX, CTS, RTS and DCD low with TX high for the owner's
cable, which are the stock's levels for code 77. No pin voltage was measured
on a phone.

The stock EL71 and S68, started with a USB cable in the same emulator, leave
DCD an input (0003) and still switch to USB (07=0B). The step belongs to the S75, so the cable
does not need it on every phone. What DCD does at the far end is unknown.
Published DCA-540 pinouts disagree: pins 5, 6 and 7 tied to ground, or through
10 kΩ. The stock drives the pin with a plain push-pull output either way.

**FW89 does the same on the S75,** only after code 77 and with USB power. DCD
returns to its earlier setting on unplug or a failed start. The first build that
did so was the first the owner's S75 enumerated with. That makes DCD the likely
cause of the earlier failure, not a proven one. The emulator does not model its
effect.
