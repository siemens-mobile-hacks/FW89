# Separating S75 attachment from USB storage

On 2026-12-22 the owner confirmed that the Linux stock capture and
[FW89 log 13](../emu-gaps/2026-12-21-s75-usb-attachment.md#log-13-on-53c1aa0e)
used the same cable on different S75s. Stock enumerated twice. Linux
could only bind pl2303 after reading descriptors. Those later driver
errors cannot explain the absence of a plug event on the FW89 phone.

The first unresolved step is whether the host sees D+ rise. The
[connector circuit and paired stock and FW89 traces](../hw/usb.md#s75-attach-path)
explain why further disk, descriptor or SIM power changes would have
no supporting evidence. The emulator synthesizes J when its PHY is
on and the host is idle. It cannot verify that voltage on the phone.

## Existing evidence first

An old Linux kernel journal from the affected phone could establish
a past successful enumeration without changing anything on either
phone. Look for `11f5:0004` and a matching USB serial in the same
connection on the same bus and port. Compare locally with the OTP
identifier from the affected phone's FW89 boot log. Keep both private.
An exact match supports a past working path. A missing match is
inconclusive because serial formats and retained history can vary.

## Independent RAM control

Use the unmodified [USB CDC ACM example](https://github.com/siemens-mobile-hacks/pmb887x-dev/tree/8c288420b1555385f2304e24c87f3cbb733ef68c/examples/usb-cdc-acm)
to remove FW89 startup, charger detection, the storage service and disk
access from the comparison. This still shares the BSP's USB driver.
The example starts USB unconditionally, sets USBHS1 before isolating
the UART and enabling the PHY, and polls for 60 seconds. It relies on
the initial VREGUSB setting. FW89 on the S75 enables the PHY first
and sets USBHS1 last, as stock does.

Build from the FW89 worktree with the ARM toolchain and the BSP's
printf submodule initialized.

```sh
cmake -S third_party/bsp/examples/usb-cdc-acm -B build/s75-cdc -G Ninja \
    -DBOARD=siemens-s75 -DBOOT=intram
cmake --build build/s75-cdc
```

The tested app.bin is 11,852 bytes with entry point 0x00082000 in
internal RAM. Its SHA-256 is
`927c5befaeafc4c663e7cc9e8e84b1149da87f5885b8e6d72aeaea53a295eb83`.

### Virtual result

Started the default S75 emulator on a disposable S75v40 copy with
`--wait-serial --accessory data-cable --serial USB=<pty>`, a separate
UART PTY and PMIC/GPIO tracing. Loaded app.bin via the FW89-hw kit's
host/boot.js at 115200 on the UART. After the startup banner, changed
IO_CONNECTOR to none, checked that the USB PTY had no data, then
changed it to usb-cable. The PMIC trace shows 07 read as 09 and written
as 0B, followed by GPIO 53 set to 500. The USB host logged
`1209:0001 interface 0 (CDC ACM)`. The USB PTY received
`Hello, world! #1 (115200 baud)` and line #2. After shutdown the
flash copy had the same SHA-256 as before loading. This validates the
loader and example together in the emulator. Physical attachment is open.

### Optional physical comparison

The [Linux launcher](../../tools/ramboot/s75-usb/README.md) uses the
existing S75 UART RAM-boot setup. Put the extracted `s75-usb` directory
inside FW89-hw. To assemble it from source, copy
`tools/ramboot/s75-usb` there and place the tested app.bin inside that
directory. The launcher verifies the hash above. From FW89-hw, use
the same UART cable and power-on procedure as for `./s75.sh chipid`.

```sh
bash s75-usb/run.sh
```

Wait for `SWAP NOW` after the UART startup banner. Then swap the
phone's UART cable for the native USB cable within that window.
The launcher watches Linux sysfs for a new `1209:0001`. No terminal or
driver is required to observe enumeration. The greetings require
an open CDC port with DTR asserted. The example disables the PHY
at timeout. A missing startup banner makes the comparison invalid.

| Observation | Interpretation |
| --- | --- |
| Affected S75 enumerates the example | The path works on this unit under BSP startup. Compare the FW89 startup and live pin and supply state with this control. No second phone needed. |
| Linux detects a device but fails to read descriptors | Attachment occurred. Investigate reset, clocks and endpoint zero separately. |
| Only the comparison S75 enumerates the same RAM payload with the same cable and port, both banners verified | The difference follows the handset under a common program. Check board revision and the D+ path before changing FW89 again. This does not identify a defective part. |
| Neither enumerates, or only the affected phone was tried and stayed silent | Inconclusive. The example also depends on BSP startup and the power state inherited from the loader. |

## When the startup banner is missing

On 2026-12-22 the owner's S75 reached the loader's `cut here` marker
after uploading 11,852 bytes. No CDC banner was reported and Linux
showed no device. The loader emits this marker after the execute
command is acknowledged. It does not confirm execution of main.
The example calls wdt_init and cgu_pll_set before its first printf.
The latter can wait indefinitely for CGU_STAT.LOCK. No evidence yet
identifies that wait as the cause.

The [RAM probe](../../test/hal/s75-usb/probe.c) writes directly
to USART0 before watchdog setup, before and after clock setup, and
after reading PMIC 07. It runs BSP usb_cdc_start and usb_cdc_poll
with the same clock settings as the example. After 16 seconds it
disables the controller, requests pull-up removal and reconnects
the UART with TX as an input until the adapter sends `S75?`.
The launcher keeps the adapter on the same PC port and requests the
report after the second prompt. Build separately from the FW89 image.

```sh
cmake -S test/hal/s75-usb -B build/s75-usb-probe -G Ninja
cmake --build build/s75-usb-probe
```

The launcher expects probe.bin and probe.mjs beside run.sh. See the
[run instructions](../../tools/ramboot/s75-usb/README.md#get-a-phone-side-report).
Each character in `power` and `lines` represents one second. Power
is PMIC 02 bit 4 at the end of that second, with ? for a failed read.
Lines is the hexadecimal mask of states seen during that second
(1 SE0, 2 J, 4 K, 8 SE1). Interpret the two fields together because
initial samples include cable exchange. Supply is the decimal PMIC
07 readback after attach (11 means 0B, -1 means read failed).
Setup ffff means no request observed. Detach reports the PMIC write
result. These readings cannot establish connector voltages.

In emulator 631b8405c5, switching from data-cable through none to
usb-cable and back gave `setup=8006 addressed=1 configured=1` with a
serial USB host, and `setup=ffff addressed=0 configured=0` without
one. Both returned their report over the UART. Both showed a reset
and USB power, so those fields alone cannot establish enumeration.
The flash copies were unchanged.

## FW89 returned during the first probe

The owner's 11,336-byte probe on 2026-12-22 reached `PMIC 07=09,
starting CDC`. That checkpoint precedes usb_cdc_start. Clock setup
returned and the PMIC responded. The subsequent silence and FW89
startup on reconnect leave the USB interval unobserved on this phone.

The four boots appended in 20261221/14/dmesg.log have these values.
Use the phone RTC since there is no common timestamp with the host.

| Phone time | PMIC 05 | Start reason | Charger at boot |
| --- | --- | --- | --- |
| 01:32:56 | 08 | none | none |
| 01:40:35 | 0A | none | none |
| 01:41:53 | 0A | key | none |
| 01:42:49 | 08 | none | none |

No new FW89 USB session appears in those boots. The PMIC flags for
0A include a register shutdown and a late watchdog. The stock decoder
prioritizes the former. See [PMIC facts 20–21](../hw/pmic.md) for prior
mixed readings. These flags do not date a watchdog expiration relative
to a cable change. The probe eventually returns from main and stops
servicing the watchdog even after a successful test.

The revised probe first runs the same controller and PMIC sequence
for six seconds with the UART adapter left in place. It turns off USB,
checks the restored supply register, switches back to UART and waits
for the PC's query. A successful round trip is required before the
cable prompt. The host uses the hardware kit's loadPayload and console
functions on one open port. This avoids a close and reopen and retains
any available FW89 startup evidence. Only the second 16-second interval
tests the native cable. Neither stage measures the external pull-up.
