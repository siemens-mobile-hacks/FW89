# One bare diagnostic for S66, S75 and S68

2026-12-13. The first feasibility check used pmb887x-emu, the Cingular S66 dump
of 2026-08-30, S75v40lg1 and S68v52. See [startup evidence](../hw/sgold-startup.md).
This is an emulator diagnostic. Production and hardware installation are outside
this result.

`os/bare/build.sh 132x176-bare` builds `build/132x176-bare/fw89-132x176.img`.
Boardgen supplies the existing S75/S68 image header (132x176) and descriptors.
The diagnostic adds a minimal S66 descriptor for the verified startup fields.
The linker limits static SDRAM to 8 MiB. SDRAM tests use the matched board's limit.

The first executable was 14,180 bytes. Each disposable flash copy contained those
same bytes from offset 0x80000, with all other bytes compared against the original.
The stock bootcores launched them normally with no PC override. All reached HB 60
after both walking-bit and own-address sweeps. GPIO62 writes covered 61 seconds of
emulator time. The last column is the longest gap in that trace.

| Profile | SCU | NOR CS0 / CS2 | HWID | CPU | SDRAM tested | Gap |
|---|---|---|---:|---:|---:|---:|
| S66 | 1A05 | 0089:880D / absent | 333 | 104 MHz | 8 MiB | 1.012 s |
| S75 | 1B10 | 0089:880D / 0089:881C | 400 | 208 MHz | 16 MiB | 1.006 s |
| S68 | 1B10 | 0020:8819 / absent | 404 | 208 MHz | 16 MiB | 1.006 s |

`FW89_BARE_HEARTBEATS=0 os/bare/build.sh --ram s66` builds the cable-only
`build/s66-ram/fw89-bare.bin`. The first payload was 22,152 bytes including the
CRC tables. The BSP loader detected PMB8875 at 115200 baud, loaded the image
at B0000000 and both checks verified 21,712 bytes at 26 MHz. The first scratch
page was A8006000. The two memory tests included A87FFFFC and reported 7 whole
MiB. No flash driver is linked. The RAM path deliberately retains the loader's
clock pending verification of self-refresh on this chip.

This supports sharing the early flash entry. It does not qualify a production
memory map, NuttX, the remaining boards or any physical device. S66 cable testing
uses the loader's memory probe before FW89 gains control. No writable filesystems
are mounted. No changes to the three existing production image memberships.

## Automated repeat

Set `FW89_FULLFLASH_S66`, `FW89_FULLFLASH_S75` and `FW89_FULLFLASH_S68` to
the matching stock inputs described above and configure the emulator as usual.
The SGOLD milestone is opt-in while these boards lack production qualification.

```sh
CHECK_BOARDS="s66 s75 s68" CHECK_TESTS=sgold-bare scripts/check.sh emu
```

The automated repeat after moving RAM EBU setup into the audited HAL used one
14,196-byte image for all three launches. Its SHA-256 was
`1c16a2319858b063c1b119f4b9d9ec5da256c7f0b24a0d528c97e57f61433177`.
The revision string is embedded, so compare hashes within a build. Each
[diagnostic package](../hw/sgold-flash.md) passed verification before and after
launch. The test compares the emulator's entire writable NOR copy with its input
after stopping. Both RAM and flash launches reached heartbeat 60. The largest
PM_WADOG interval measured on the S66 cable path including loader activity was
1.525 s. S65 straps with S66 flash failed identification before the memory test.
Flipping a bit at offset 0x24 of the S66 cable image stopped the first CRC check.

These tests cover three flash paths and one cable path. They do not establish
absence of out-of-range bus cycles or unchanged-value NOR writes by trace, nor
do they exercise scheduled operation. The [stock matrix](../hw/sgold-stock.md)
documents the remaining emulator limits.

## S66 NuttX shell

P3, 2026-12-13. This cable diagnostic uses the same PMB8875 handover as the
bare RAM test. The loader leaves the clock at 26 MHz. NuttX uses 128 VIC sources
and maps 8 MiB of SDRAM. The NOR is mapped read-only. No NOR writer, card,
paging pool or stock filesystem is linked. Only procfs is mounted. See
[SGOLD startup](../hw/sgold-startup.md) for the register sources.

Use the same Cingular S66 input as above, a configured emulator and the
repository's Python environment. Run the following from the repository root.

```sh
CHECK_BOARDS=s66 CHECK_TESTS=sgold-nsh scripts/check.sh build emu
```

The first command below builds only. The second replays this build under its own instance name.

```sh
python3 tools/fw89.py build --board s66 --config nsh --ram -j 4
python3 test/emu/sgold_nsh.py --board s66 --name sgold-shell --no-build
```

The payload is `build/s66-ram-nsh/nuttx-nsh.bin`. The test runs the BSP
serial loader at 115200 baud on the emulator's serial bridge. It compares
the full 32 MiB run copy to its input after stopping the emulator. Inspect
`build/run/sgold-shell/serial.log` and `trace.log` for the shell and GPIO
observations. The P3 run used only the serial console.

The first guarded run used 250,796 transferred bytes and ended BSS at
0xA803F798. Stack coloration and a 256-byte context-switch guard were enabled.
Both image checks passed, the FIQ self-test completed and GPTU0 measured
26,005,000 Hz against STM, with 100 interrupts for 100 scheduler ticks.
The shell ran NuttX's `ostest` to exit 0 in 124.19 guest seconds between the
two uptime samples. The longest GPIO62 watchdog interval including the
loader was 1.473 seconds. The NOR bytes were unchanged.

| Measurement (bytes) | Before ostest | After ostest |
|---|---:|---:|
| Heap free | 8,117,168 | 8,117,064 |
| Largest free block | 8,115,728 | 8,115,728 |
| Idle stack used of 2,024 | 424 | 424 |
| Shell stack used of 4,048 | 1,336 | 1,336 |

This only exercises an emulated cable boot. The bare flash overlay remains
limited to 128 KiB. It cannot take this shell payload. Flash packaging for
NuttX, peripherals and physical operation are separate milestones.

## P4 S66 display and input

The S66 NSH RAM target now boots with a synchronous LR38826 color and
edge test and logs keypad events on the same console. Reproduce in the
emulator with the S66 base configured as above.

```sh
CHECK_JOBS=4 CHECK_BOARDS=s66 CHECK_TESTS=sgold-nsh scripts/check.sh lint build emu
```

The first passing pilot transferred 260,420 bytes. The 132×176 capture
has a one-pixel white perimeter, a black 15×15 square just inside the
upper left, and six vertical bars in red, green, blue, yellow, magenta and
cyan order. It matched the generated expected image pixel for pixel.
A synchronous frame took 94.4 ms, about 10.6 frames/s before rendering
at the loader clock. The shared input service delivered a press, long
press and release for all 24 contacts including End via PMIC. Only End
suppressed repeats. The NOR copy remained byte-identical.

The emulator sees the expected light writes and PMIC identification.
It cannot establish actual panel brightness, physical LED routing or safe
operation on a phone. See the [signal observations](../hw/sgold-s66-peripherals.md)
and [light write limits](../hw/pmic-stock-writes.md).

The combined P4 run measured 94,415 µs per frame, 100 interrupts in
100 ticks, 123.36 guest seconds through ostest and a maximum watchdog
interval of 1.360 s. The final heap had 8,055,672 bytes free and
8,054,336 contiguous. Idle and NSH peak stack usage remained 424/2,024
and 1,336/4,048 bytes respectively.

## S66 RAM kit, 2026-12-13

The owner explicitly accepted an exception to the CF75 qualification
blocker for **S66 RAM diagnostics only**. CF75 is still excluded. No
production flash installation or other handset is covered by the exception.

The first kit used FW89 `e2eea5d0` with BSP `e0a5937`. The emulator used
a different terminal for the host and the serial bridge, so the installed
kit's BSP loader handled keyboard forwarding, Ctrl-] and every transfer at
115200 baud. Separate cold boots used writable copies of the S66 Cingular
control. Every retained 32 MiB copy matched its input after the run.

| Mode | File bytes | Observed in emulation |
| --- | ---: | --- |
| chipid | 5,228 | SCU_MANID 1823, SCU_CHIPID 1A05 |
| bare | 22,264 | HWID 333, 26 MHz, 8 MiB, SDRAM OK 7, watchdog service stopped after HB 20 |
| nsh | 262,900 | Interactive free, ps and cat /proc/uptime on the same terminal, 8,055,488 bytes free |
| fw89 | 571,332 | Trimmed UI Home → Menu → About → Menu → Home |

Ctrl-] disconnects the host terminal. The watchdog message establishes the
bare program's intent only. Physical power-off, actual panel behavior and
return to stock require separate evidence. The later full application
image remains an emulator target outside this exception.

### Revised kit and physical S66 observations

The replacement FW89 binaries at `dd451c95` were 22,892 bytes for bare,
263,308 for NSH and 571,748 for the trimmed UI. All three passed the
S66 emulator, rejected a C65 profile with 07 straps on the same S66 NOR
and left their NOR copies unchanged. Bare also rejected the S65 profile
and an S65 bootcore on S66 pins.

The owner's physical logs give the following results.

* `s66-chipid.log` recorded SCU_MANID 1823 and SCU_CHIPID 1A05.
* `s66-bare.log` from the first kit passed image check a but rejected
  unconfigured straps 07 before the SDRAM test. The owner confirmed
  normal power-off and a successful return to stock on this attempt.
* `s66-bare-2.log` recorded both image checks, `raw=07 input=46/46`,
  board S66 HWID 333 at 26 MHz, 8 MiB SDRAM and `SDRAM OK 7`. The
  [input configuration](../hw/sgold-startup.md#s66-cable-strap-sampling-2026-12-13)
  resolved the identification failure without accepting another pattern.
  Heartbeats were consecutive from 1 through 21. After HB 20 the
  diagnostic stopped servicing PM_WADOG and printed the shutdown
  warning. The loop in `os/bare/main.c` continues while the watchdog
  expires, so HB 21 is expected. The log ends there. It cannot confirm
  physical power-off or a stock restart for this second attempt.

### First NSH and UI sessions on the physical S66

The owner's dd451c95 NSH and UI cable logs both showed 07 before strap
setup, 46/46 afterwards, two successful image checks and the FIQ selftest.
Both ran at 26 MHz and reported 100 ticks in 400 GPTU0 interrupts.
NSH reached the prompt, ran free, ps and cat /proc/uptime (32.55 s),
with 8,055,072 bytes free and a largest block of 8,053,632 bytes.
The LR38826 pattern transfer succeeded in 143,775 us but light setup failed.
The owner could see a dim frame in the UI run. The shell returned EIO
while the input task continued to log Down and Center presses and releases.
The backlight error had become the event loop's exit condition.

The revised shell reports a backlight error and leaves the UI running.
The S66 driver checks the [PMIC transfer handshake](../hw/pmic-stock-writes.md#s66-ram-light-read-and-stop-handshake)
and logs the ID or failed phase. A disposable build forcing refusal of
the PMIC ID reached Home, Menu, About, Menu and Home with no PMIC writes.
That build was discarded.

### Second NSH and UI sessions on the physical S66

The owner’s 06f864a5 NSH run read FC twice, reported a 143,750 µs pattern
transfer and light 1, then recorded Up and End. The UI read FC once and
reached Home. The log ended at keys 0 despite physical key presses.
The owner reports a dark display while normal stock illumination works.

The next RAM diagnostics follow the [stock master and dual PWM order](../hw/pmic-stock-writes.md)
and log 07, 12, 13 and 14 after enabling both channels. They leave the
supply untouched. The emulator returns 09, 40, 40 and 20 respectively.
The physical values are unknown. The UI input worker reports poll count,
events and raw keypad ports for 30 seconds. A poll count of -1 means
that the state lock was busy when sampled.
