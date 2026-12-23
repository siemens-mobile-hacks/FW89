# S75 USB check for Linux

Two ways to find out why a phone doesn't appear on a PC's USB port, without FW89's storage: watch
the PC's port while the phone runs as installed, or load a small USB program into the phone's RAM.
Nothing here writes the flash. How to read the results is in
[doc/hw/usb.md](../../../doc/hw/usb.md#where-an-attachment-stops).

## Observe a running phone without a loader

This mode works with the already installed firmware. It needs a direct Linux
xHCI port, Python 3 and tracefs access. Run it from the FW89 tree. No RAM
upload or UART adapter is involved.
From the directory containing this script the command is
`sudo python3 -I observe.py`.

```sh
sudo python3 -I tools/ramboot/s75-usb/observe.py
```

Start with the phone disconnected. The tool checks tracing before it
prints the connection prompt. It monitors for 25 seconds. It prints
device IDs and disk sizes as they appear, then the root-port events
in timestamp order. Use the port number for the phone.
Only the root port is visible to this trace behind an external hub.
Keep other USB connections stable. The optional `--check` verifies
tracing without waiting for a device. `--replay FILE` reads an existing
text trace or previous observer output without privileges. The reported
interval is between the first connected and disconnected observations.
The speed code before port enable is a clue only. A brief low-speed
code does not establish a functioning low-speed device.

The observer creates and removes a private [ftrace
instance](https://docs.kernel.org/trace/ftrace.html#instances). It enables only the two [xHCI port
status
events](https://github.com/torvalds/linux/blob/v6.12/drivers/usb/host/xhci-trace.h#L483-L515). The
status bits come from
[PORTSC](https://github.com/torvalds/linux/blob/master/drivers/usb/host/xhci-port.h). It reads sysfs
device and block metadata. It never opens a block device or sends USB commands. A disk marked rw is
advertised writable. Only a separate write and readback can verify persistence. The host desktop may
still automount disks. Eject them before disconnecting.

## Prepare the RAM programs

Build them with the ARM toolchain and the bsp's printf submodule
initialized:

```sh
cmake -S test/hal/s75-usb -B build/s75-usb-probe -G Ninja && cmake --build build/s75-usb-probe
cmake -S third_party/bsp/examples/usb-cdc-acm -B build/s75-cdc -G Ninja \
    -DBOARD=siemens-s75 -DBOOT=intram && cmake --build build/s75-cdc
```

Put `probe.bin` and `probe.mjs`, or `app.bin`, beside `run.sh`, and that directory
into `FW89-hw`. `test/hal/s75-usb-cdc-low` builds the same example with SERIAL_EN
low from the start (no startup banner; not tried on a phone).

Run `bash run.sh --check` to verify the binary
and locate the loader without opening the UART. The launcher uses
Python 3 and the kit's Node.js loader. If tsx is missing it uses
`bsp/boot.sh`, which may install dependencies using pnpm.

## Get a phone-side report

Run `bash run.sh probe` with the powered-off S75 connected to UART.
Leave the PC end of the USB-to-UART adapter plugged in throughout.
Keep the native USB cable connected to the PC and ready at the phone.

1. Briefly press the red key at `Waiting for BootROM`.
2. Leave UART connected through `S75 SELF`. This checks that the phone
   can start USB, wait six seconds and return a report to the adapter.
   Only move the phone to native USB at the separate `SWAP NOW` prompt.
3. At `SWAP BACK` about 17 seconds later, move it back to UART.
   Do this even if Linux detected no device. Do not press power again.
4. Keep the lines from `cut here` through `S75 RESULT`. If the first
   stage fails, leave UART connected and keep the last checkpoint.
   If FW89 boots, the probe has ended. Keep any turn-off and charger
   lines the launcher found.

The probe opens the kit's serial port once via `probe.mjs` and keeps
it open throughout the test. The first report is taken with the UART
adapter attached. Its power and line states describe that adapter.
Use the second report to assess native USB.

Each character of `power` and `lines` stands for one second. `power` is the
PMIC's USB power bit at the end of it (? for a failed read). `lines` is the
hexadecimal mask of line states seen in it (1 SE0, 2 J, 4 K, 8 SE1). `supply` is
PMIC register 07 in decimal (11 means 0B, -1 a failed read), `setup=ffff` means no
request came. With a USB host the emulator gives `setup=8006 addressed=1
configured=1`. None of this measures a voltage.

The instrumented RAM program uses the BSP CDC control endpoint. It
records enumeration in RAM and sends results over UART. It does not
export disks or send CDC greetings. Exit status 1 includes the case
where the phone returned a report but Linux never saw the device.

## Run the original CDC example

1. Connect the **powered-off S75** to your FT232R UART boot cable.
   Close any serial terminal using that port. Have the native USB cable ready.
2. Run `bash run.sh`.
3. At `Waiting for BootROM`, briefly tap the red power key.
4. At **SWAP NOW**, unplug UART at the phone and plug in the native USB
   cable connected to Linux. The program runs for 60 seconds. Watch the
   computer terminal. The phone screen can stay dark.

`PASS` means Linux saw a new CDC device with ID `1209:0001`. This
program only tests USB attachment. It exposes no disks. A timeout means
Linux did not expose that ID during the window. It cannot identify the
cause. A missing startup banner means the RAM load was never confirmed.
Ctrl+C stops monitoring on the PC. The example times out on its own.
Never give app.bin to a flasher.

If you have multiple UART adapters, select the correct port, for example
`DEV=/dev/ttyUSB1 bash run.sh`. The script also accepts
`FW89_HW=/path/to/FW89-hw` if the kit lives elsewhere.

## Comparing another S75

If the comparison phone normally uses its own Preloader89, set `LOADER`
to that existing binary or its directory containing
`preloader-siemens-pmb8876.bin`. This applies to both modes and does
not change the shared kit. Use the same probe.bin for both phones.

```sh
LOADER=/path/to/phone/boot bash run.sh probe --check
LOADER=/path/to/phone/boot bash run.sh probe
```

The check only verifies local paths, file type and the RAM program
hash. The phone must acknowledge the selected preloader before the
program can be uploaded. A timeout at this point gives no information
about native USB. A V_KLay .vkd profile cannot be passed as a
Preloader89 binary. Do not put key material in the command line.

## Optional check of existing Linux logs

This works without a phone connected. Copy the affected phone's FW89
`dmesg.log` here and run `bash run.sh history`.
Alternatively, pass the path to the phone log after `history` and,
optionally, a saved Linux kernel log as the next argument.

The checker compares the phone's OTP identifier with stock Siemens
USB serials locally. It prints only counts. A match shows Linux has
seen that identifier before. Zero matches are inconclusive.

## Source

The packaged app.bin is the unmodified [BSP USB CDC ACM
example](https://github.com/siemens-mobile-hacks/pmb887x-dev/tree/8c288420b1555385f2304e24c87f3cbb733ef68c/examples/usb-cdc-acm)
built for `siemens-s75` with `BOOT=intram`. The launcher checks the binary's SHA-256 before opening
the UART.
