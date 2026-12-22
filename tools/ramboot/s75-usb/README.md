# S75 USB check for Linux

Extract the `s75-usb` folder into your working `FW89-hw` directory.
Run the commands below from `FW89-hw`, where `s75.sh` lives.
The download includes the compiled CDC example. It uses the kit's
installed Node.js loader and Python 3. No build or flash step is needed.

## Run the phone check

1. Connect the **powered-off S75** to your FT232R UART boot cable.
   Close any serial terminal using that port. Have the native USB cable ready.
2. Run `bash s75-usb/run.sh`.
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
`DEV=/dev/ttyUSB1 bash s75-usb/run.sh`. The script also accepts
`FW89_HW=/path/to/FW89-hw` if the kit lives elsewhere.

## Optional check of existing Linux logs

This works without a phone connected. Copy the affected phone's FW89
`dmesg.log` into `s75-usb` and run `bash s75-usb/run.sh history`.
Alternatively, pass the path to the phone log after `history` and,
optionally, a saved Linux kernel log as the next argument.

The checker compares the phone's OTP identifier with stock Siemens
USB serials locally. It prints only counts. A match shows Linux has
seen that identifier before. Zero matches are inconclusive.

## Source

The packaged app.bin is the unmodified [BSP USB CDC ACM example](https://github.com/siemens-mobile-hacks/pmb887x-dev/tree/8c288420b1555385f2304e24c87f3cbb733ef68c/examples/usb-cdc-acm)
built for `siemens-s75` with `BOOT=intram`. The launcher checks the
binary's SHA-256 before opening the UART.
