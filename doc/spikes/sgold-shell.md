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
FW89_FULLFLASH_CX70, FW89_FULLFLASH_M65, FW89_FULLFLASH_C75 and FW89_FULLFLASH_ME75 to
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
Use the alternate M65 stock control with CJKT. The original M65v58
stopped before the stock UI. CF75 remains blocked at stock control, so
a successful seven-profile run still leaves the eight-profile milestone
open. No physical tests.

## Sirius

Use FW89_FULLFLASH_CX75 (v25) and FW89_FULLFLASH_M75 (alternate,
descriptor 21D774). These use the same images and commands as R65,
with `CHECK_TESTS=sgold-sirius` or `--profile sirius`. Both have 16 MiB.
The [Sirius notes](../hw/sgold-sirius.md) describe detection, the S1D13732
bridge and the unknown numeric M75 ID, reported as zero. Only these two
models get the extra 8 MiB of heap. Verification compares the stock light
register subset and checks the total heap against the detected size.

## SK65 and SK65 RU

The SK65 profiles use direct serial DIF, both flash dies and the same
[stock SK65 v50 base](../hw/sgold-stock.md). Set FW89_FULLFLASH_SK65
and FW89_FULLFLASH_SK65RU to that file. Use `CHECK_TESTS=sgold-sk65`
with `CHECK_BOARDS=s66` or `--profile sk` in the standalone shell test.
Use `--profile all` for every unblocked R65, Sirius and SK65 case.

For manual emulator use, select the keyboard with the package command.
Keep the shared payload untouched and select fresh output paths.

```sh
python3 tools/sgold/package.py --board sk65ru --base "$FW89_FULLFLASH_SK65" \
    --image build/s66/fw89-s66.img --out tmp/sk65ru-flash.bin
python3 tools/sgold/package.py --board sk65ru --base "$FW89_FULLFLASH_SK65" \
    --image build/s66-ram/fw89-s66.bin --ram --out tmp/sk65ru-cable.bin
```

The flash file is a disposable emulator fullflash. The cable file goes
through the BSP loader while the emulator has an untouched copy of v50.
Use `--board sk65` for US keycaps. The eight-byte layout tag follows
the shared payload, so neither its SHA-256 nor its page CRCs change.
Pass `--verify` to check either output again.

The automated test drives the Hall switches through
`qom-set /machine/peripheral/SLIDER open false` and `true`. It checks the
resulting debounced levels, a simultaneous Q/W chord, all 60 physical
contacts including End, and the shared RU Shift contact. This is an
input-event diagnostic. Text applications and language selection are
outside the diagnostic shell. See [SK65 hardware facts](../hw/sgold-sk65.md).

## Multi-profile emulator qualification

With all the fullflash variables above, the following builds one pair,
checks package integrity and tests all eleven unblocked profiles on both
paths. Allow time for the 100-cycle navigation and key holds.

```sh
CHECK_BOARDS=s66 CHECK_TESTS='sgold-package sgold-r65 sgold-sirius sgold-sk65' \
    CHECK_JOBS=3 scripts/check.sh lint build emu
```

The package test checks each exact payload against the shared binaries
and compares bytes outside the permitted overlay to the stock reference.
It requires rejection of altered descriptors, capacities, model names,
corrupted firmware, a correctly hashed oversize firmware image and wrong
SK65 layout metadata. On SK65 the cable check also rejects a PMB8876
header with a recomputed SHA-256. Use the shared bare checks separately
for runtime CRC rejection and S66/S75/S68 startup. The three existing
SGOLD2 release smoke tests are independent.

```sh
CHECK_BOARDS='s66 s75 s68' CHECK_TESTS=sgold-bare CHECK_JOBS=3 scripts/check.sh build emu
CHECK_BOARDS='el71 s75 s68' CHECK_TESTS=fw89-release CHECK_JOBS=3 scripts/check.sh build emu
```

These are emulator diagnostics and smoke tests. Production image parity,
physical installation and full release performance are separate work.

For longer tests, use `--no-build --artifacts PATH` on sgold_shell.py.
Copy `s66/fw89-s66.img`, `s66-ram/fw89-s66.bin` and
`s66-ram/gen/board.c` under that directory, preserving their relative
paths. This pins the payloads and key table even when a separate
`scripts/check.sh emu` preparation rebuilds the main output directory.

### M65 follow-up

Using the alternate M65 control from [stock controls](../hw/sgold-stock.md),
the shared diagnostic passed `--profile m65 --cycles 100 --all-keys` on
both paths. Each run verified the idle, menu and bottom-row captures, 22
mapped keys and byte-identical NOR. Flash boot measured 7,945,480 bytes
minimum free, largest block 7,941,184. Cable boot measured 7,387,528 and
7,383,232 respectively. Both reported 5,668 of 16,336 stack bytes used.
