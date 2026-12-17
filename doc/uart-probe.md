# S66 and NewSGOLD UART transfer diagnostic

This is a standalone RAM program. It uses the Siemens BSP preloader and
a fixed SDRAM receive buffer. It has no NOR driver, filesystem, arbitrary
address command or flash write command. The optional startup file is
**test data only**. The host uploads only the board's probe as code.
The same data can be sent to a different supported phone for comparison.

## Linux USB capture for S66 or S75 with the FT232

From the folder containing FW89-hw, with the S66 off, run once.

```sh
node FW89-hw/uart-probe/probe.mjs --board s66 --keyed -d /dev/ttyUSB2 \
  --usbmon 2>&1 | tee s66-usbmon.log
```

For the S75 comparison keep the FT232 on the same USB port. With
the S75 off, use its own keyed kit. On 2026-12-17 the physical S75
acknowledged the standard EBL upload but timed out before the probe
started. No USB comparison was obtained. Stop if the preloader times
out. The S66 and S68 keyed kits are handset-specific.

```sh
DEBUG=bsl,preloader89 node FW89-hw/uart-probe/probe.mjs \
  --board s75 --keyed -d /dev/ttyUSB2 --usbmon 2>&1 | tee s75-usbmon-keyed.log
```

Use the FT232 (0403:6001). Close other serial clients. Linux needs
Python 3, sudo and the usbmon kernel module. The runner checks the
tty in sysfs and loads usbmon if necessary. Both privileged commands
use `sudo -n` and fail immediately if a password is required. Start the phone once at the BootROM prompt.
Allow about 2–3 minutes. Leave the serial client running as your user.
Keep raw serial tracing disabled. The S75 command logs boot status only.

After the chip report the runner starts a Python helper through sudo
to open the bus monitor and then drop privileges. Linux usbmon supplies
events for the selected bus. The helper discards other devices, input
and non-bulk events, and processes the selected FT232 bulk OUT transfers
only between each ready acknowledgement and the corresponding report.
It emits counts, timing, length histograms and hashes. No raw payloads
or USB traces are saved. Boot, control commands and diagnostic readbacks
are outside the measurement windows.

The 12 FIFO trials alternate continuous, 63-byte and 64-byte host writes
at 230400 baud, four trials each. Each sends the same synthetic 126976
bytes with a trailing marker. Read the final usbSummary and the usb object
in each trial. Exit 2 means one or more checks failed. Keep the log.

- Check `valid` first. Drops, truncation, missing submissions or
  completions, short completions and USB errors invalidate a comparison.
- `submitted` and `completed` are byte totals. `sizes` counts host
  USB request sizes. `hostMatch` requires the expected size and SHA-256.
- If `hostMatch` is true but the phone reports extra bytes, those bytes
  were absent from the host submissions seen by usbmon. If it is false
  on a valid capture, check the host path first. A true
  `phoneMatchesSubmission` means the phone reported the submitted length
  and CRC32.
- The [Linux usbmon interface](https://docs.kernel.org/usb/usbmon.html)
  observes host requests and completions. It cannot establish physical
  USB packet boundaries, retransmissions or the FT232 UART waveform.

### Physical S66 and FT232 USB capture, 2026-12-17

All 12 measurement windows in `s66-usbmon.log` had exactly 126976
bytes submitted and completed. The submission SHA-256 and CRC32 matched
the generated pattern every time. There were no dropped events, pending
requests, truncations, USB errors, UART overruns or framing errors.

| Host write | Bulk OUT requests per trial | Clean phone trials | Extra bytes in trial order |
| --- | --- | ---: | --- |
| Continuous | 496 × 256 | 1/4 | 192, 0, 192, 192 |
| 63 bytes | 2015 × 63 plus 1 × 31 | 4/4 | 0, 0, 0, 0 |
| 64 bytes | 1984 × 64 | 2/4 | 0, 0, 64, 64 |

The phone CRC32 matched the FF prefix extended by each reported excess
and the intact end marker. The five discrepancies arose downstream of
the host submissions observed by usbmon. A physical UART trace would
be needed to tell whether the FT232 emitted the extra bytes or the
receiver counted them locally. The capture does not establish a faulty
adapter or a repeated USB packet.

Together with the earlier paired 63/64-byte trial, 63-byte writes passed
10/10 and 64-byte writes passed 6/10. These are FIFO RAM tests. The
optional sieflasher `write --safe-write` mode (fd8d9bc) starts at 63,
falls back to 32 and 16 on explicit transfer CRC rejection and verifies
programmed blocks by reading back. The S66 password loader receives
one byte at a time. Its reliability with this mode is still unmeasured.

### Physical S75 comparison with the same FT232, 2026-12-17

The handset-specific S75 preloader replied 8 ms after acknowledgement.
The PMB8876 probe reported chip 1b10 and completed all 12 FIFO trials
at 230400 baud in 116 seconds. The S75 and S66 USB captures had identical
trial order, host request size counts and submitted data hashes. Each
of the 24 windows submitted and completed 126976 bytes with no capture
errors, UART framing errors or overruns.

| Write schedule | S66 clean | S75 clean | S75 extra bytes in trial order |
| --- | ---: | ---: | --- |
| Continuous | 1/4 | 1/4 | 0, 128, 192, 256 |
| 63 bytes | 4/4 | 4/4 | 0, 0, 0, 0 |
| 64 bytes | 2/4 | 2/4 | 64, 0, 0, 128 |

The S75 counted 768 extra bytes in total and the S66 counted 704.
Each reported CRC32 matched the extended FF prefix with the intact
marker shifted by the excess count. The symptom therefore reproduces on
both PMB8875 and PMB8876 using the same FT232. It is independent of the
password loader in these trials because the RAM probe handled reception.
The shared FT232 path merits investigation, but both phones also use
the same receiver implementation. These logs cannot isolate the adapter.

Including the earlier six S66 trials per burst size, 63-byte writes
passed 14/14 and 64-byte writes passed 8/14. This supports retaining
63 bytes as the initial safe-write burst size. These measurements cover
the FIFO probe only and do not verify a physical flash write.

## Private Windows x64 comparison

Extract the entire private ZIP on Windows 10 or 11 x64. Use the same
FT232, PC, physical USB port and S75 as for the Linux capture. Run
`Run S75.cmd`, select the FT232 COM port, then briefly press red once
at the BootROM prompt. The log appears beside the launcher. The S66
launcher runs the same comparison on the other handset. `Check kit.cmd`
loads the binding and checks the images without opening a port.

The Windows runner uses the Windows virtual COM driver, the same
serialport-rs 1.2.0 library, keyed upload function, RAM images, pattern,
FIFO settings and 12-trial schedule. It records COM driver metadata
when available, transfer timing and phone reports. It does not capture
USB requests. Inspect host TX times before comparing results. OS timers
can change burst spacing. An extra-byte failure on native Windows shows
that Linux is not required for the symptom. A clean Windows run alone
cannot isolate the driver from other platform differences.

### Building the private ZIP

Keep all private inputs and the resulting ZIP outside Git. Use an
installed hardware kit with dependencies and both handset-specific
preloaders. Run the following from FW89. The builder verifies the two
downloads by digest and copies the remaining dependencies from the BSP.
The OS driver must already expose the FT232 as a COM port.

```sh
mkdir -p tmp/win-uart
curl -fSL https://nodejs.org/dist/v22.22.1/node-v22.22.1-win-x64.zip -o tmp/win-uart/node-v22.22.1-win-x64.zip
curl -fSL https://registry.npmjs.org/@serialport-rs/win32-x64/-/win32-x64-1.2.0.tgz -o tmp/win-uart/win32.tgz
python3 tools/uart_probe/package_windows.py ../FW89-hw tmp/win-uart ../FW89-hw/FW89-UART-Windows-x64-private.zip
```

## One-command session

For a fresh S66 investigation the following command runs 22 cases on
one RAM boot and records one log. Existing individual runs remain valid.
Use the S66 service cable with the matching private kit. Start the phone
once at the BootROM prompt. Allow about 3–6 minutes at 230400 baud.

```sh
node FW89-hw/uart-probe/probe.mjs --board s66 --keyed -d /dev/ttyUSB2 \
  --suite --startup FW89-wt/hw-from-stock/tmp/private/install/2-startup_From_0008.bin \
  2>&1 | tee s66-uart-suite.log
```

The runner reads the startup sector as data. It runs all six standard
patterns in single-byte and FIFO modes, the omitted-trailer, marked and
numbered FIFO checks, then continuous, 512-, 63- and 64-byte window
trials. It finishes with single-byte reception of startup data in
63-, 64- and 32-byte bursts. Each case runs once, so this is a diagnostic
screen. Use the repeated measurements below for reliability comparisons.
Speed and adapter remain fixed throughout.

The final JSON lists failed cases as mode/pattern/burst bytes/added gap
in ms. Data failures continue to the next case and give exit code 2.
A protocol error stops the session with exit code 1. Once the receiver
has connected, a partial summary shows how many cases finished.
No contact with the phone is needed between cases.

## First test

Use a charged battery and a service cable. Close other serial clients.
Run from the directory containing FW89-hw. Keep the phone off until the
runner says `Waiting for BootROM`, then start it as for BSP cable boot.
No VKD or flasher command is involved. For the S66 that boots through
`FW89-hw/bsp-keyed/boot.sh`, use the following command. The runner
loads the probe directly through the same BSP. Do not start boot.sh
separately. Omit `--keyed` for the standard BSP.

```sh
node FW89-hw/uart-probe/probe.mjs --board s66 --keyed -d /dev/ttyUSB2 \
  --speed 230400 --repeat 2 \
  --startup FW89-wt/hw-from-stock/tmp/private/install/2-startup_From_0008.bin \
  2>&1 | tee s66-uart.log
```

Expect a chip report, 12 case results and a completion line. The screen
can stay dark. The receiver keeps serving the watchdog. After completion
or interruption, disconnect and remove the battery to end the session.
A fresh invocation requires a fresh cold start.

**If the preloader times out or normal firmware starts, stop.** Save the
log. No pattern is sent before the receiver handshake. Normal firmware
can mount storage independently of this diagnostic. Do not change or
restore any flash sector to make the diagnostic start. The standard
preloader timed out on the recovered S66. On that physical handset
the matching keyed BSP successfully booted FW89 8fd673d5 at 921600
baud. Start the probe at 230400 to reproduce the earlier transfer
conditions. Test 921600 separately.
The keyed kit passed all 12 transfers above on the recovered S66
emulator snapshot. The entire 32 MiB flash copy remained byte-identical.
The physical results below differ from the emulator.

## S66 password loader compatibility

The S66 hardware log showed an EBL acknowledgement, then `RX 1500`
and unanswered Preloader89 HELLO requests. The probe never ran.
The older sieflasher password boot still worked at 230400 baud in
the emulator with the recovered FW89 snapshot and the handset's VKD.
That loader supports flash reads but lacks the RAM upload and execute
commands needed to launch this probe. Other VKDs may use different loaders.

Do not send a flash write as a diagnostic. Even a deliberately incorrect
checksum can match if the data changes in transit. Use the keyed RAM boot path above. A run on another supported board with the same cable, adapter
and startup file can serve as a control.

## S66 hardware results, 2026-12-17

The keyed probe ran on PMB8875 1a05 at 230400 baud with single-byte
reception and continuous host writes. Each trial sent 131072 bytes and
one XOR byte. The table counts observations of the sticky overrun flag.
One observation can cover several errors.

| Pattern | First round | Second round |
| --- | --- | --- |
| FF | CRC matched, 1 overrun | Trailer FF instead of 00, 4 overruns |
| 00 | 2 bytes short, 2 overruns | 2 bytes short, 3 overruns |
| 55 | Clean | 1 byte short, 2 overruns |
| AA | 1 byte short, 1 overrun | Clean |
| Random | Clean | 1 byte short, 1 overrun |
| Startup | Trailer FF instead of 9A, 3 overruns | Trailer FF instead of 9A, 1 overrun |

There were 18 overrun observations and zero framing errors. Three of 12
trials passed all checks. Trial 11 first differed at zero-based offset
79483 and first showed overrun at count 79484. Regenerating the random
payload, appending its XOR and removing byte 9E at offset 79483 gives
131072 bytes with CRC32 2760468840, exactly matching the receiver.
The 51408 positional differences are consistent with one deletion.

Both startup trials preserved the payload and its XOR of 9A but recorded
FF in the trailer slot. That would trigger the password loader's checksum
rejection. The long FF run hides any internal shifts. The RAM probe
cannot establish precisely what the password loader received.

At 921600 the probe returned its chip report but the host did not get
the eight-byte ready reply to the first 20-byte command. No test pattern
was sent. The 230400 FIFO run used the same probe, chip report,
patterns and settings except for receiver mode.

| At 230400 baud | Single | FIFO |
| --- | ---: | ---: |
| Clean trials | 3/12 | 10/12 |
| Overrun observations | 18 | 0 |
| Framing errors | 0 | 0 |
| Short reads | 5 | 0 |
| FF in the checksum slot instead of the expected byte | 3 | 2 |

FIFO occupancy peaked at two bytes. In FIFO trials 1 (FF) and 6
(startup), the only difference in each returned dump was at offset
131072. Both retries passed. The receiver stops at length + 1, so an
extra FF within a long FF run could occupy the checksum slot before
the real trailer arrives. A changed trailer also fits these results.

### Test for extra bytes

Keep the same cable and adapter. Run from the directory containing FW89-hw.

```sh
node FW89-hw/uart-probe/probe.mjs --board s66 --keyed -d /dev/ttyUSB2 \
  --speed 230400 --mode fifo --patterns ff-no-xor,ff-marked,ff --repeat 4 \
  2>&1 | tee s66-uart-extra.log
```

- `ff-no-xor` sends only 131072 FF bytes. A clean run waits one second
  for receive idle, reports a null trailer and has `extraBytes: 0`.
  A positive value proves the probe counted more bytes than the host
  submitted for this trial. The receiver stops at the first extra byte.
  A negative value indicates a short read.
- `ff-marked` replaces the last 16 data bytes with hex 30 through 3F.
  A one-byte delay in that sequence and 3F in the checksum slot support
  insertion before the marker. An intact marker with an incorrect trailer
  narrows the discrepancy to the end of the transfer.
- `ff` repeats the original unmarked control with the XOR trailer.
  These tests alone cannot localize an extra byte to the adapter,
  electrical link, UART or receiver software.

### FT232 results and longer capture

On the S66 with an FT232 cable at 230400 in FIFO mode, 9/12 trials
passed with no framing or overrun flags in any trial. In trial 1 the
host submitted 131072 FF bytes without a trailer. The receiver counted
131073. This is a lower bound because the receiver stopped at capacity.
In marked trials 2 and 11, none of the 16 marker bytes appeared in the
capture. All three failing captures matched the CRC32 of 131073 FF
bytes (1841809048). If insertion alone explains the marked trials,
at least 17 extra FF bytes preceded the marker. The actual count and
source remain unknown. All four ordinary FF controls passed.

Run the following on the same FT232 cable first. For an adapter comparison
repeat with the PL2303 at the same speed, changing the port and log name
as needed.

```sh
node FW89-hw/uart-probe/probe.mjs --board s66 --keyed -d /dev/ttyUSB2 \
  --speed 230400 --mode fifo --patterns ff-window --size 126976 --repeat 8 \
  2>&1 | tee s66-uart-window-ft232.log
```

The host sends 126960 FF bytes and the 16-byte marker without XOR.
The receiver accepts up to 131073 bytes and stops after one second
of idle. A clean trial reports `extraBytes: 0` and `markerOffset: 126960`.
Compare the shift in marker offset with the signed net byte count.
A null offset means the complete marker was absent. If `capacityReached`
is true the capture may be truncated. The smaller transfer also changes
the host write length, so a clean run cannot exclude a size-specific issue.

### FT232 receive lengths and numbered blocks

At 230400 baud in FIFO mode the S66 counted the following lengths
in the eight 126976-byte window trials. All offsets are zero-based.

| Trials | Received bytes | Extra bytes | Marker offset |
| --- | ---: | ---: | ---: |
| 1, 6, 7, 8 | 126976 | 0 | 126960 |
| 2, 3, 5 | 127040 | 64 | 127024 |
| 4 | 127104 | 128 | 127088 |

All eight CRC32 values matched an FF prefix followed by the intact
marker at the reported offset. No capture reached capacity or reported
framing errors or overruns. The 64-byte increments suggest checking for
repeated blocks. The uniform prefix cannot identify duplicated data
or distinguish the host, adapter and receiver.

```sh
node FW89-hw/uart-probe/probe.mjs --board s66 --keyed -d /dev/ttyUSB2 \
  --speed 230400 --mode fifo --patterns ff-blocks,ff-window \
  --size 126976 --repeat 6 2>&1 | tee s66-uart-blocks-ft232.log
```

The numbered variant puts a zero-based little-endian index into the first
two bytes of each 64-byte block. It retains the end marker. On mismatch
the host checks each aligned block against the original bytes. A positive
`blocks.repeats` with `unknown: 0` and `completeInOrder: true` means
removing the exact repeats restores the original stream. The first 12
exceptions show received byte offset, next expected index and observed
index. An unaligned insertion can prevent subsequent block matches.
The unnumbered control tests whether interrupting FF runs changes the result.

### FT232 numbered comparison, 2026-12-17

All six numbered transfers passed. The six alternating unnumbered
controls gained 128, 0, 0, 64, 64 and 128 bytes respectively. Together
with the earlier eight window trials, the S66 results at 230400 baud
with FIFO enabled were as follows.

| Pattern | Clean | +64 bytes | +128 bytes |
| --- | ---: | ---: | ---: |
| Numbered every 64 bytes | 6 | 0 | 0 |
| Continuous FF until the end marker | 6 | 5 | 3 |

The marker stayed intact. Reconstructing each stream with the observed
prefix length reproduced all 20 CRC32 values. No capture filled the
buffer or reported framing errors or overruns. The excess lengths are
multiples of 64, but no numbered block repeated. The control contains
no unique block identifiers. These results cannot establish USB packet
duplication or assign the extra bytes to a particular component.

### S68 with PL2303

The FT232 cable used on the S66 does not fit this S68. This comparison
changes both the adapter and handset. On 2026-12-17 the standard S68
preloader upload received an ACK on PMB8876 followed by `RX 1500` and
five unanswered HELLO requests. Installed FW89 started. No speed change
or pattern transfer occurred. The trace alone does not establish why.

Use the handset-specific S68 kit with the service cable and no charger.
Observe the [charging hold](hw/charging-overvoltage.md). Keep the private
kit out of source control and do not reuse it on another handset.

```sh
DEBUG='bsl*,preloader89*' node FW89-hw/uart-probe/probe.mjs \
  --board s68 --keyed -d /dev/ttyUSB3 --speed 230400 --mode fifo \
  --patterns ff-blocks,ff-window --size 126976 --repeat 6 \
  2>&1 | tee s68-uart-blocks-pl2303-keyed.log
```

The keyed runner passed one round of both patterns on the standard S68
emulator fixture with unchanged flash. A separate FW89 image with
synthetic identity timed out at the preloader. Neither fixture validates
this handset's credentials. Stop if installed FW89 starts again.

### Physical S68 result, 2026-12-17

The keyed preloader replied 8 ms after the EBL acknowledgement. The
speed change succeeded and the RAM probe reported chip 1b10. The
two hardware runs used identical pattern hashes, sizes, sequence,
FIFO mode and 230400 baud. Each row covers one six-round paired run.

| Handset and cable | Numbered blocks clean | Continuous FF clean |
| --- | ---: | ---: |
| S66 with FT232 | 6/6 | 2/6 |
| S68 with PL2303 | 6/6 | 6/6 |

All 12 S68 trials received 126976 bytes with the marker at 126960,
matching CRC32 and zero framing or overrun flags. Both the phone and
cable changed. This comparison cannot identify the source of the
extra bytes on S66.

To test a host-side workaround on the original S66 and FT232, alternate
continuous writes and paced 512-byte writes with the same FF pattern.

```sh
node FW89-hw/uart-probe/probe.mjs --board s66 --keyed -d /dev/ttyUSB2 \
  --speed 230400 --mode fifo --patterns ff-window --size 126976 \
  --bursts 0,512 --gap 0 --repeat 6 2>&1 | tee s66-ft232-pacing.log
```

The 512-byte variant waits 23 ms after each write even at zero added gap.
This changes both write boundaries and timing. It tests a possible
mitigation in the RAM probe, without establishing flash-loader reliability.

### S66 FT232 pacing results, 2026-12-17

At 230400 baud with FIFO, both variants passed rounds 1 and 5 only.
The receive marker shifted by the excess count in every failed trial.
All 12 CRC32 values matched the observed FF prefix and intact marker.
No framing error, overrun or capacity limit was reported.

| Host writes | Extra bytes by round | Total extra | Mean host TX |
| --- | --- | ---: | ---: |
| Continuous | 0, 64, 192, 128, 0, 128 | 512 | 5574 ms |
| 512 bytes, 23 ms wait | 0, 128, 192, 128, 0, 128 | 576 | 5739 ms |

The 512-byte schedule added about 3% to host TX time with no observed
improvement. The paired outcomes could reflect changing conditions
over time. They do not establish duplication at any particular layer.

Compare 63 and 64 bytes per host write using the same 3 ms wait after
each full write. Both keep the same long FF prefix. The adapter can
buffer or combine host writes, so this tests a workaround only.

```sh
node FW89-hw/uart-probe/probe.mjs --board s66 --keyed -d /dev/ttyUSB2 \
  --speed 230400 --mode fifo --patterns ff-window --size 126976 \
  --bursts 63,64 --gap 0 --repeat 6 2>&1 | tee s66-ft232-63-64.log
```

### S66 FT232 63/64-byte results, 2026-12-17

| Burst bytes | Clean | Extra bytes by round | Mean host TX |
| --- | ---: | --- | ---: |
| 63 | 6/6 | 0, 0, 0, 0, 0, 0 | 6229 ms |
| 64 | 4/6 | 0, 0, 128, 64, 0, 0 | 6128 ms |

All 12 CRC32 values matched the observed FF prefix and intact marker.
No framing or overrun flags were reported. The 63-byte schedule took
101 ms longer per 126976-byte transfer on average. It is the best
candidate among the tested FIFO window schedules. Six clean transfers
do not establish reliability for the password loader. Host writes can
be buffered together and this comparison did not capture USB traffic.
The actual startup write previously succeeded at 32 bytes with pacing
and byte-for-byte verification. Keep that separate from the FIFO data.

## Comparisons

1. Run the first command on S75 with the same cable, host port, speed
   and test data. Change `--board s66 --keyed` to `--board s75` and use a new
   log name. Supported boards are s66, s75, s68 and el71. Observe the
   [charging hold](hw/charging-overvoltage.md) on S68 and EL71.
2. On a failing combination repeat the run with `--mode fifo`. Default
   `single` disables RX FIFO, polls RX status, acknowledges it and reads
   one byte, similar to the reference ChaosBoot receiver. FIFO mode
   drains available bytes together. Both modes enable error checks.
   Neither runs the handset's actual VKD code.
3. Compare identical payloads with and without pacing by adding
   `--patterns startup,random --bursts 0,32 --gap 4`. Zero sends the
   entire data buffer in one call. A positive burst sends that many bytes
   at a time and waits the ceiling of 8N1 wire time plus the gap in ms,
   including before the final XOR byte. At 230400, 32 bytes gives a
   nominal 6 ms interval. To vary the gap independently, repeat with
   `--bursts 32 --gap 0`. Keep the baud rate fixed.
4. Change just the adapter, then just the baud rate. Record adapter
   model, cable and handset with each log. A single pass cannot establish
   a reliable threshold. Do not use flash writes as diagnostic trials.

Default patterns are ff, 00, 55, aa, deterministic random and, if supplied,
startup. Each is 131072 bytes followed by an 8-bit XOR. Use `--size 4096`
for a shorter trial. The startup file must always be exactly 131072 bytes.
The December S66 startup has 130712 consecutive FF bytes after offset
360 and XOR 0x9A. The longest FF run in the corresponding body is 1025
bytes. The previous failures included entirely FF sectors, but some
identical sectors also succeeded. Burst size, timing and trial order all
changed in the successful 32-byte retry.

## Reading the JSON lines

- `receivedIncludingXor` should be length + 1. A one-second receive idle
  timeout ends a short trial. A missing byte can shift the trailer into
  the data. The first mismatch is an offset in the received stream.
- `rxXor` and `trailer` reproduce the loader's comparison. `match` also
  requires count and CRC32 agreement over the whole stream. The CRC32
  can catch errors that cancel in XOR. On mismatch the host requests
  a RAM dump, verifies its CRC32 against the receiver report and prints
  up to eight differing byte positions. It does not save the full dump.
  Use only non-sensitive test inputs. A corrupt return path stops the run.
- `framing` and `overrun` count observed status flags. Sticky flags can
  coalesce. `firstFlagAt` counts bytes consumed when a flag was observed.
  Overruns point toward servicing the receiver too slowly. Framing
  errors suggest checking baud accuracy and the waveform at the RX pin.
  Zero flags alone cannot prove correct reception.
- `fifoPeak` is the maximum observed RX occupancy, at most one in single
  mode. `txMs` measures host write and drain, `rxUs` includes the ready
  reply and host turnaround. Host write boundaries need not survive USB
  buffering. `bg`, `fdv` and `fpi` record the probe's UART clock setup.
- A clean probe with continued VKD failures leaves loader timing, clock
  setup and host serial stack differences open. Capture both UART
  directions independently to distinguish transmitted and received bytes.
  The emulator checks the protocol and cannot validate the cable.

## Build and regression checks

From FW89 with the project's ARM toolchain and BSP dependencies installed,
run `sh tools/uart_probe/build.sh`. The runner can also be used from
`tools/uart_probe/probe.mjs` with the binaries in `build/uart-probe`.
For a hardware kit copy the runner, `usbmon.py` and the four .bin files into
`uart-probe/` beside the kit's `bsp/`. All probe runs use the Node
dependencies installed in `bsp/`. The only additional file for keyed
runs is the private `bsp-keyed/boot/preloader-siemens-pmb8875.bin`
(S66), `bsp-keyed-s68/boot/preloader-siemens-pmb8876.bin` (S68) or
`bsp-keyed-s75/boot/preloader-siemens-pmb8876.bin` (S75).
In `uart-probe/` run
`sha256sum *.bin probe.mjs usbmon.py > SHA256SUMS`. The runner checks the selected
payload against the manifest before opening the device.

The opt-in test is `CHECK_TESTS=uart-probe scripts/check.sh emu`.
Alternatively run `python3 test/emu/uart_probe.py --board s66 --name uart-s66 --no-build`
with FW89_FULLFLASH_S66 pointing at the stock snapshot. The test runs
both modes on disposable copies and compares each flash after emulator
shutdown. Its `--selftest` deliberately flips two bits at offsets 9 and
17 that preserve XOR, then omits one trailer. Expected mismatches are
excluded from the final failure count.
