# SGOLD graphical diagnostic

P5, S66, emulator only. See [the serial tests](sgold-bare.md) for the
stock reference and environment. Keep the original fullflash read-only.
Both paths start the existing compact FW89 UI and app manager. The idle
screen shows the model and build in place of unmeasured time and card
status. The status bar shows free heap. Center opens the main menu.
About opens a screen, the right soft key goes Back and End returns to idle.
Other applications show an unavailable label and selecting one gives a
notice. The shell omits power management, persistent storage, networking,
telephony, the media service, Java and user applications.

## Build and test

From this worktree with the Python environment activated, a configured
emulator and FW89_FULLFLASH_S66 pointing to the Cingular reference, use

```sh
CHECK_BOARDS=s66 CHECK_TESTS=sgold-shell CHECK_JOBS=4 scripts/check.sh lint build emu
```

This produces the same images as

```sh
python3 tools/fw89.py build --board s66
python3 tools/fw89.py build --board s66 --ram
```

The cable payload is `build/s66-ram/fw89-s66.bin`. The test uses the
BSP loader at 921600 baud, both CRC checks, the loader's 26 MHz clock
and no card. All code and UI assets are resident. The initial experiment
placed the wallpaper at A9034C5C in D89's paged range, causing a data
abort. The diagnostic linker excludes paging and reserves at least 3 MiB
between the end of BSS and the end of physical SDRAM.

The 104 MHz flash image is `build/s66/fw89-s66.img`. Its diagnostic
header describes a bounded test slot with an empty stock pointer.
It is not an installation image. To prepare a disposable emulator file
and launch the graphical diagnostic manually, use a new output path.

```sh
python3 tools/sgold/package.py --board s66 --base "$FW89_FULLFLASH_S66" \
    --image build/s66/fw89-s66.img --out tmp/s66-shell.bin
python3 tools/emu/emu.py start s66-shell --device siemens-s66 \
    --flash tmp/s66-shell.bin --sim none --serial
python3 tools/emu/emu.py wait s66-shell --serial 'ui: shown home' --timeout 60
python3 tools/emu/emu.py key s66-shell kp_enter
python3 tools/emu/emu.py shot s66-shell tmp/s66-menu.png
python3 tools/emu/emu.py stop s66-shell
python3 tools/sgold/package.py --board s66 --base "$FW89_FULLFLASH_S66" \
    --image build/s66/fw89-s66.img --out build/run/s66-shell/flash.bin --verify
```

The [overlay check](../hw/sgold-flash.md) compares every byte outside
the exact image with the original. In the emulator, the patched copy may
use the default ESN. No service in the diagnostic uses subscriber identity.

## Qualification

The test waits for each release and the rendered screen in the guest.
It compares reviewed RGB captures of idle, the first menu page and the
last row, excluding the variable heap and commit text. Each cycle opens
the menu, wraps to Video and back, selects About, returns with Back and
exits with End. The final sequence tries an unavailable app. Every run
checks the initial board and CPU identity, stack and heap, watchdog
intervals, absence of resets and exact NOR contents.

The first S66 shell ran 100 cycles per path with 604 releases each.
Minimum free / largest free were 7396984 / 7392688 bytes on RAM boot and
7945672 / 7941376 on flash boot. Peak UI stack use was 5668 of 16336 bytes.
These are P5 measurements, before linking additional display support.

## Shared R65 diagnostic

The S66 build now produces one shared pair of emulator images. Each
profile uses the same payloads and its own unmodified stock base.
Set FW89_FULLFLASH_S66, FW89_FULLFLASH_S65, FW89_FULLFLASH_CX65,
FW89_FULLFLASH_CX70, FW89_FULLFLASH_C75 and FW89_FULLFLASH_ME75 to
the [audited revisions](../hw/sgold-stock.md). Use the matching model
for both `--board` in package.py and `--device siemens-...` in emu.py.

```sh
CHECK_BOARDS=s66 CHECK_TESTS=sgold-r65 CHECK_JOBS=4 scripts/check.sh lint build emu
```

This adds press, hold, repeat where supported and release checks for all
mapped keys. For a shorter functional check after building both payloads,
run the following with either a profile name or `r65`.

```sh
python3 test/emu/sgold_shell.py --board s66 --name sgold-smoke --no-build \
    --profile r65 --all-keys --cycles 2
```

Two cycles do not qualify the 100-cycle or 60-second requirements.
M65 and CF75 remain blocked at stock control, so even a successful
six-profile run leaves the eight-profile milestone open. No physical tests.

## Sirius

Use FW89_FULLFLASH_CX75 (v25) and FW89_FULLFLASH_M75 (alternate,
descriptor 21D774). These use the same images and commands as R65,
with `CHECK_TESTS=sgold-sirius` or `--profile sirius`. Both have 16 MiB.
The [Sirius notes](../hw/sgold-sirius.md) describe detection, the S1D13732
bridge and the unknown numeric M75 ID, reported as zero. Only these two
models get the extra 8 MiB of heap. Verification compares the stock light
register subset and checks the total heap against the detected size.
