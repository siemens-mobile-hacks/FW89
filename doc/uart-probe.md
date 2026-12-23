# UART transfer probe

A RAM program and PC runner that measure whether bytes sent to a phone over the service cable arrive
intact. Use it when flashing or RAM loading reports checksum errors. It uses the bsp's preloader and
a fixed SDRAM buffer, and has no flash driver, file system or write command. Supported boards: s66,
s75, s68, el71.

## What it showed

At 230400 baud with the receive FIFO on, transfers of long runs of FF through an FT232 adapter gain
bytes, in multiples of 64, on both a PMB8875 (the owner's S66) and a PMB8876 (the owner's S75). The
marker at the end stays intact, only shifted. No framing error or overrun is reported.

| Host write (126976 bytes, FF then a marker) | S66 clean | S75 clean |
|---|---:|---:|
| continuous | 9/24 | 1/4 |
| 512 bytes, 23 ms wait | 2/6 | – |
| 64 bytes | 6/10 | 2/4 |
| 63 bytes | 10/10 | 4/4 |

- **Writes of 63 bytes never failed (14/14); 64-byte writes passed 8/14.** sieflasher's
  `write --safe-write` therefore starts at 63 bytes, falls back to 32 and 16 when the loader rejects
  a checksum, and reads back what it wrote. Its reliability with the S66's password loader hasn't
  been measured.
- A Linux USB capture shows that the PC submitted exactly the right bytes each time. The extra ones
  come from the adapter, the line or the receiver; which is unknown.
- Data with a number in every 64-byte block passed 6/6 on the S66 while the plain FF control failed
  4 of 6.
- An S68 with a PL2303 cable passed 12/12. Phone and cable both differ from the failing pairs.
- **Without the FIFO** (one byte at a time, as the ChaosBoot loader receives) the S66 also loses
  bytes: 3 of 12 trials clean, 18 overruns. With the FIFO 10 of 12, no overruns.
- At 921600 the S66's probe sent its chip report, but the PC got no reply to its first command.
- On the S66 the flash sectors whose writes failed were all FF, but some equal sectors succeeded. A
  retry in 32-byte writes with pauses succeeded and read back byte for byte.

## Running it

Use a charged battery, close other serial programs and keep the phone off until
`Waiting for BootROM`. Run from the directory that contains `FW89-hw`. On the S68 and EL71 observe
the [charging hold](hw/charging-overvoltage.md): no charger.

```sh
node FW89-hw/uart-probe/probe.mjs --board s66 --keyed -d /dev/ttyUSB0 --speed 230400 \
  --mode fifo --patterns ff-window --size 126976 --bursts 63,64 --gap 0 --repeat 6 2>&1 | tee s66-uart.log
```

Expect a chip report, one JSON line per case and a completion line. The screen can stay dark. The
probe keeps the watchdog served; to end the session, unplug and take the battery out. Every run
needs a cold start.

**If the preloader times out or the normal firmware starts, stop.** No pattern is sent before the
receiver answers. Don't change or restore flash to make the probe start, and never use a flash write
as a test: an incorrect checksum can match by accident when the data changes on the way.

`--keyed` uses a preloader that carries the phone's own boot key
([hw/uart-boot.md](hw/uart-boot.md#facts) fact 24), for a phone whose installed firmware doesn't
supply it. Such a preloader belongs to one handset: keep it out of Git and don't use it on another.
Leave `--keyed` out for the standard one.

| Option | Meaning |
|---|---|
| `--mode single` (default), `fifo` | one byte at a time without the FIFO, or draining the FIFO |
| `--patterns` | `ff`, `00`, `55`, `aa`, `random`, `startup`; `ff-no-xor`, `ff-marked`, `ff-window`, `ff-blocks` |
| `--startup FILE` | a 131072-byte file sent as test data only, for example the S66's startup sector |
| `--size`, `--repeat` | bytes per case (131072), rounds |
| `--bursts`, `--gap` | bytes per host write (0 = all at once) and extra ms after the wire time |
| `--suite` | 22 cases in one session, 3–6 minutes. Needs `--startup` |
| `--usbmon` | capture the adapter's USB transfers (Linux, FT232, S66 with `--keyed` or S75) |

- `ff-window` sends FF and a 16-byte marker, without a checksum byte, and accepts more than it
  expects. `ff-blocks` also numbers every 64-byte block, so that repeats can be told from other
  extra bytes.
- To compare, change one thing at a time: phone, cable, speed, mode, burst size.

**USB capture.** `--usbmon` needs Python 3, the usbmon module and `sudo -n` without a password. It
runs 12 cases (continuous, 63 and 64 bytes) and records counts, sizes and hashes of the bulk
transfers, never the data. Check `valid` first. `hostMatch` means the PC submitted the right bytes;
`phoneMatchesSubmission` that the phone counted the same. It sees what the PC submits, not the
packets on the bus.

**Windows.** `tools/uart_probe/package_windows.py HW_KIT DOWNLOADS OUT.zip` packs the runner with
Node.js for Windows x64, for the same 12 cases without the USB capture. `DOWNLOADS` holds
<https://nodejs.org/dist/v22.22.1/node-v22.22.1-win-x64.zip> under its own name and
<https://registry.npmjs.org/@serialport-rs/win32-x64/-/win32-x64-1.2.0.tgz> as `win32.tgz`; the script checks their
digests. The kit holds handset keys, so keep it private. No result from Windows is recorded, and a
clean run there alone wouldn't isolate the driver.

## Reading the JSON lines

- `receivedIncludingXor` should be length + 1. A one-second pause ends a short trial. A missing byte
  can shift the trailer into the data. The first mismatch is an offset in the received stream.
- `rxXor` and `trailer` are the loader's comparison. `match` also needs the count and the CRC32.
  After a mismatch the host reads the buffer back, checks its CRC32 and prints up to eight differing
  positions.
- `extraBytes` and `markerOffset`: how many bytes too many (negative: too few) and where the marker
  was found (null: not complete). With `capacityReached` the count is a lower bound.
- `blocks.repeats` with `unknown: 0` and `completeInOrder: true` means that exact repeats explain
  the excess.
- `framing` and `overrun` count observed flags, which can stand for several errors. Overruns point
  to a receiver that is served too slowly, framing errors to the baud rate or the signal.
- `fifoPeak` is the fullest the FIFO was seen, `txMs` the host's write and drain, `bg`, `fdv` and
  `fpi` the UART's clock setup.
- Exit code 2 means a data failure, 1 a protocol error.

A clean probe with a flasher that still fails leaves the loader's timing, its clocks and the PC's
serial stack as candidates.

## Build and test

`sh tools/uart_probe/build.sh` builds into `build/uart-probe`; `tools/uart_probe/probe.mjs` runs
from there. For the hardware kit copy the runner, `usbmon.py` and the four `.bin` files into
`uart-probe/` beside its `bsp/`, and run `sha256sum *.bin probe.mjs usbmon.py > SHA256SUMS` there:
the runner checks the program before it opens the port. Keyed preloaders are
`bsp-keyed/boot/preloader-siemens-pmb8875.bin` (S66),
`bsp-keyed-s68/boot/preloader-siemens-pmb8876.bin` and
`bsp-keyed-s75/boot/preloader-siemens-pmb8876.bin`.

`CHECK_TESTS=uart-probe scripts/check.sh emu`, or
`python3 test/emu/uart_probe.py --board s66 --name uart-s66 --no-build`, runs both modes on copies
of a flash and compares the flash afterwards. The emulator checks the protocol, not the cable.
