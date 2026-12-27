# boardgen

Turns FW89 board overlays (`boards/<board>.toml`) plus their boards in hwdb ("the bsp board" below)
into C tables, a NuttX defconfig fragment and `flashmap.json`, for one flash image: one board, or
the boards of an image of `boards/images.toml` (D84). How the firmware uses them is in
[../../doc/architecture.md](../../doc/architecture.md#3-boards). Python 3.11 or newer, standard
library only. The SGOLD phones (PMB8875) have no overlays: see
[SGOLD boards](#sgold-boards).

```sh
python3 tools/boardgen/boardgen.py --board el71 --out build/el71/gen
python3 tools/boardgen/boardgen.py --image sgold2-132x176 --out build/sgold2-132x176/gen
python3 tools/boardgen/boardgen.py --board s75 --image sgold2-132x176 --out DIR  # the S75's
python3 tools/boardgen/boardgen.py --board s75 --check        # check only, write nothing
```

`--board B` alone makes an image of B only (the RAM payloads, nsh, bare and the host tests);
`--image I` the image I with every board it lists; both, B's files as the image I has them (its
`flashmap.json` names the image).

Options: `--boards DIR` (default `boards/`), `--hwdb DIR` (default the submodule
`third_party/hwdb`). `--image-into-apps` lets the image run into the apps area on every board (debug
builds). Errors print `boardgen: error: <file>: <message>` and exit 1. Files whose contents haven't
changed are not rewritten, so their timestamps stay.

## Images (`boards/images.toml`)

```toml
phones = ["el71", "s75", "s68", ...]   # enum fw89_phone, numbered from 1; only ever appended

[image."sgold2-240x320"]
boards = ["el71", "e71"]
id = "240x320"                          # 1-8 characters: the image header's board field

[image."sgold2-132x176"]
boards = ["s75", "s68"]
id = "132x176"
```

One image carries every board it lists; the firmware finds the phone at start
(`hal/src/board/board_detect.c`) and `fw89_board()` gives its descriptor. What C code needs at
compile time must be the same for every board of an image, or boardgen refuses it: the CPU, the RAM
size, the panel's size, the backlight, the PMIC and its I2C address, the flash base and size, the fw
and apps regions, and `image_into_apps`. A GPIO name that is a different pin on two of the boards is
allowed, but gets no `FW89_GPIO_` define; only the boards' own tables hold its pins.

## What it reads

- **The overlay** `boards/<board>.toml`. The board name is 1–8 of `a-z 0-9 _` (it goes into the
  image header and C macro names).
- **The images** `boards/images.toml` (above); a `--boards` directory without one uses FW89's.
- **The bsp board** it names, from `third_party/hwdb/board/`, with its `extends` chain and each
  file's `[board] mixins` (merged after its base, before the file itself) resolved as hwdb's
  `Sie::BoardMetadata` does: tables merge key by key, arrays of tables are concatenated, other
  values in a later file replace earlier ones. hwdb's multi-line inline tables (TOML 1.1) are joined
  first, since `tomllib` reads TOML 1.0.
- **The CPU's GPIO numbers** from `soc/pmb887x/<cpu>.cfg` (`.gpio` lines), and the board's GPIO
  names from its `[gpio.aliases]`, as hwdb's `gen_headers.pl` resolves them.
- **The flash chips' geometry** from hwdb's CFI dumps, `chip/flash/cfi/<vid>-<pid>.hex` (AMD parts:
  `<vid>-<pid1>-<pid2>-<pid3>.hex`), for each `cfi-flash` peripheral.

Nothing in the submodule is written or run.

## Overlay keys

The keys fw89img reads (`[flash]`, `[[flash.region]]`, `[bootcore]`, `[dsp]` mask, stream and
hashes, `[audio]` script, hashes and lengths, `hardware_id`) are described in
[../fw89img/README.md](../fw89img/README.md#board-files). boardgen adds:

```toml
bsp = "siemens-el71"       # the bsp board (third_party/hwdb/board/<bsp>.toml)
hardware_id = 408          # optional: the value the start checks

[dsp]
personality = "el71-0801"  # the DSP command sequence for the stream (doc/hw/dsp-audio-el71.md)

[panel]
driver = "jbt6k71"         # one of PANELS in overlay.py; the bsp's LCD0 type, unless other_drivers has it
other_drivers = ["pcf8882"]  # optional: the panels fitted too, which the start tells apart (S75, C81)
backlight = "pmic"
width = 240
height = 320
rotation = 180             # optional, default the bsp's or 0

[light]                    # required: the backlight path (doc/hw/backlight.md)
boost = "led2"             # what starts VBOOST: "led2" (the PMIC's LED2 to an external step-up,
                           #   LIGHT_CONTROL bit 2) or "vboost" (SUPPLY_ENABLE_2 VBOOST_EN)
torch = "w2182"           # optional, default "none". EL71 uses "gpio" and both LED pins in rest_low.
interlock = "w2182_flash"  # optional, default "none": VBOOST starts only while the W2182 holds
                           #   the flash LED off
rest_low = ["LED_FL_TRIG"] # optional: pins on VBOOST put in output low before it starts

[adc]
battery = "M_1"            # the ADC input of the battery; the bsp's part on it must be a voltage-divider

[keys]                     # role = the bsp's key name (matrix or END_KEY)
soft_left = "SOFT_LEFT"    # required: soft_left, soft_right, center, up, down, left, right,
volume_up = "VOLUME_UP"    #   end, volume_up, volume_down
app_switcher = "BROWSER"   # optional: send, app_switcher (without it END opens the switcher), camera,
                           #   music, play_pause

[key_names]                # optional: what Settings, Keys calls a role's key when that isn't the usual
music = "voice_memo"       #   name (KEY_LABELS in overlay.py): the key of a text in keys.key

[slider]                   # optional: the slider's position switches, by GPIO name
gpio = ["OPEN_CLOSE_SW1", "OPEN_CLOSE_SW2"]

[card]                     # required when the bsp board has an SD_SLOT, refused otherwise
detect = "high"            # MMC_CD's level with a card: "high" or "low"
detect_needs_power = true  # the level is valid only while MMC_VCC_EN powers the card

[exit]                     # optional: the stock's crash and turn-off log (doc/hw/exit-crashlog.md);
layout = "a-half"          #   "a-half" (EL71, E71, S68, C81) or "contiguous" (S75). Needs a "spare"
                           #   flash region named EXIT

[sleep]                    # optional
wake_external = true       #   the external wake-up line ends a sleep too (doc/hw/clocks.md fact 34)

[usb]                      # optional
clk48m_div2 = true         #   USB leaves phase 4 at 96 MHz and halves only CLK48M (doc/hw/usb.md)

[radio]                    # optional, without it the phone's own case in hal/src/rf/rf.c
tx = "s75"                 #   the S75's transmitter telegrams and receiver supply (doc/hw/gsm-l1.md)
afc_save = false           # optional, default true: whether the AFC fields of EEFULL may be saved (D8)

[charging]                 # required: charging as the stock does (doc/hw/charging.md)
enabled = true
charge_control_write = "clear_set"  # CHARGE_CONTROL: "clear_set" or "value" (facts 48, 66)

[detect]                   # required: the flash the start's ID probe finds (D84)
flash = [                  # die sets [CS0, CS2] ("CS3" may follow): "VVVV:DDDD <size>M", "* <size>M"
	["0089:880D 32M", "0089:881C 32M"],  # (any ID of that size) or "none"; one set must match
]

[[pmic.stock]]             # required: the stock's PMIC writes that depend on its type
types = [0, 1]             #   (doc/hw/pmic.md facts 16, 24-36): the stock types 0-5 it knows,
                           #   each in one entry
start = [[0x07, 0x01], [0x06, 0x0D]]  # [register, value] written at start, in order (optional)
light = [0x01, 0x05]       # LIGHT_CONTROL, boost off and on
rf_voltage = [0x00, 0x08]  # RF_VOLTAGE with VRF1, then VRF2
supplies_card = [0x0D, 0x1D]  # SUPPLY_ENABLE_1, the SIM's supply off and on
switch_mux_5_mask = 0x3F
# ... and one entry with unknown = true in place of types: an identification it doesn't know

[[stock_ffs]]              # required: each stock file system volume (doc/storage.md); a RAM boot
name = "FFS_0"             #   programs and erases only these. FFS_ and one more character
mount = "/data"            # a slash and 1-15 letters a-z
layout = "sgold2"          # "sgold2" or "elka"
start = 0xA1C00000         # whole erase blocks inside the data region, no overlap
blocks = 222
ids = 0xFFFA               # 0x10-0xFFFF
first = 32                 # optional: the first block used, below `blocks`
records = 256              # optional, 16-2048: records a block the index has room for (default by size)
chunk = 2048               # a power of two, 256-4096

[battery]                  # required: the gauge (doc/hw/battery.md facts 15-19)
curve = [[3398, 1000], [3590, 970], [4141, 0]]  # [mV, used capacity per mille], rising in mV,
cutoff_mv = 3480           #   used falling to 0; the battery is empty at cutoff_mv
cutoff_floor_mv = 3210     # empty at any load (the stock's lowest loaded cut-off, fact 19)
start_min_mv = 3200        # a normal start needs more (doc/hw/charging.md fact 23)
cutoff_loaded_mv = 3400    # optional, these seven together: the cut-offs adapt to the drop in
cutoff_loaded_max_mv = 3720  # transmit bursts (facts 48-51)
cutoff_min_mv = 3260
cutoff_max_mv = 4050
burst_drop = [[220, 204, 174, 145, 124, 102], ...]  # rows for 900/850, 1800, 1900 MHz
burst_drop_low = [241, 227, 155]
burst_drop_max = [460, 328, 340]
```

Unknown keys are refused, so typos don't go unnoticed.

## Checks

On top of fw89img's flash-map rules (no gaps or overlaps, regions aligned to `block`, the map covers
the flash, BCORE/EELITE/EEFULL kept, exactly one fw and one data region, at least one apps region,
fw at base + 0x80000, every apps region within 32 MiB of fw, at most 16 regions (an image header
lists at most 10, which fw89img checks);
`[flash] image_into_apps = true` lets the image run past fw into the apps region right after it,
whose apps area then starts after the image's end, D111):

- `[flash] apps_min` and `apps_max` are the lowest and the highest place `/data` may start on a phone
  (D154): erase block addresses around the data region's `start`, which is the default and the
  lowest that FW89 offers. `apps_max` keeps the apps area within 32 MiB of fw. The updater ends at
  `apps_min`, and a PC's apps file covers the area at least up to there.
- `[flash] size` is the sum of the bsp's flash chips and `block` is their largest erase block (256
  KiB on the EL71's M58PR512LE, 128 KiB on the S75's Intel chips, whose four 32 KiB parameter blocks
  fall inside the data region) or a multiple of it (the C81 uses the S75's chips in 256 KiB blocks);
- `dsp.mask` is the bsp's DSP ROM version (the board's `[soc.DSP] rom-version`, else the CPU's
  `.dsp_rom_version`); accepted hashes need a stream address;
- `[audio]` (optional): accepted script hashes need a script address and one length in
  `script_words` each; they go into the board's descriptor (`audio_script_addr`,
  `audio_script_hashes`, `audio_script_sha256`, `audio_script_words`), so a shared image picks the
  script of the phone it starts on;
- the bsp's LCD0 type is the panel driver or one of the other drivers, the rotation agrees with the
  bsp's and is a multiple of 90;
- every required key role is set, names a key the board has, and no key has two roles;
- every bsp key has a FW89 key code, uses matrix lines the board has, and the digits, `*` and `#`
  exist; the END key's line resolves (through the PMIC's `ON_OFF_OUT`);
- the battery channel exists and is a divider; slider GPIO names resolve;
- `[card]` is given exactly when the bsp board has an `SD_SLOT`, and `MMC_CD` and `MMC_VCC_EN`
  resolve;
- `[battery]`: 2-32 points of 2000-5000 mV, mV rising, used capacity (0-1000) never rising and
  ending at 0, the floor at most the cut-off and that at most the last point's mV;
- `[light] interlock` is "w2182_flash" exactly when the bsp's GPU is the W2182, which also sets the
  descriptor's `w2182` and `FW89_IMAGE_HAS_W2182`;
- `[exit]` has its EXIT region, and each `[[stock_ffs]]` a name and mount of its own;
- `[detect]`: the CPU has a known chip ID, every die set has a die on CS0;
- `[[pmic.stock]]`: types 0-5, each once, and exactly one entry for an unknown identification;
- for an image of several boards: the compile-time facts above are the same on each.

## Outputs (`--out DIR`)

| File | Contents |
|---|---|
| `board.h` | the image's compile-time facts: `FW89_IMAGE_ID` (the image's name, or the board's for an image of one board), `FW89_IMAGE_BOARDS`, `FW89_IMAGE_HAS_<PHONE>`; `FW89_BOARD_*` for the CPU, RAM size, panel size, backlight, PMIC type and I2C address; `FW89_FLASH_*` for the base, size and the fw region, the apps regions as `FW89_FLASH_APPS_COUNT` and `FW89_FLASH_APPS_SPANS` (`{start, size}` pairs in address order) with `FW89_FLASH_APPS_AFTER_IMAGE` when `image_into_apps`, and `FW89_FLASH_DATA_MIN_START` and `FW89_FLASH_APPS_MIN`; `FW89_GPIO_<name>` for every bsp GPIO name of any of its boards that is the same pin on all that have it; `enum fw89_phone`, `enum fw89_panel`, `enum fw89_key` and `enum fw89_role`; `struct fw89_board`, the descriptor, with `fw89_boards[]`, `fw89_board()`, `fw89_board_set()`, `fw89_board_is(phone)` and `fw89_board_has_gpio(pin)` |
| `board.c` | per board its tables (keys and matrix lines, ADC, slider, battery curve, flash regions, stock FFS volumes, detection die sets, the stock's PMIC values per type) and its descriptor in `fw89_boards[]`: name, bsp, phone, chip, hardware ID, bootcore, panel and rotation, card and its detect, light, EXIT log layout, PMIC revision, DSP ROM, personality and accepted stream hashes, audio script, key roles, END key, flash block and map version, data region; the pointer `fw89_board()` returns, in SRAM that survives the start (`.sram_noinit`) on the phone, set by the detection |
| `defconfig.fragment` | `CONFIG_RAM_SIZE` and `CONFIG_FW89_*` image options (image name, panel size, whether any board has a card), declared by FW89's NuttX board Kconfig |
| `flashmap.json` | fw89img's board data: the board file's keys with decimal integers, plus `"format": 1`, `"board"`, `"bsp"` and the source files, and `"image"` (the image's id) when the board shares its image. `fw89img --flashmap FILE` reads it. An image of several boards has one `flashmap-<board>.json` each |

**Key codes** are the same on every board: `KEY_NAMES` in `overlay.py`, numbered from 1, with
`FW89_KEY_NONE` = 0. They become part of the SDK, so new names are only ever appended.

**ADC values:** the channels come from the bsp's analog parts whose pin is an ADC input
(`"ADC:M<n>"`): a `voltage-divider` (input -[r1]- ADC -[r2]- GND, its input the `battery` part's
voltage) or a `resistor` to ground. `value` is the bsp's emulated input: the resistance in ohms for
a resistor channel, the input voltage in mV for a divider. Firmware must not treat it as a
calibration.

## SGOLD boards

The 16 PMB8875 boards of the `sgold-132x176` image come from tables in the code instead of
overlays. `tools/fw89.py` calls `r65_files(out, shell=, full=)` in `boardgen.py` for them; the
command line doesn't offer it. `shell` takes all 16 boards, without it only the S66; `full` adds the
card. It writes `board.h`, `board.c` and `defconfig.fragment`, no `flashmap.json`.

| Table | Where | Contents |
|---|---|---|
| `R65` | `boardgen.py` | each board's hardware ID (0: unknown) and mobile type |
| `R65_MODEL`, `R65_BSP` | `boardgen.py` | model names, and the bsp board of phones without one of their own |
| `R65_MAPS`, `SGOLD_MAPS`, `SGOLD_APPS`, `SGOLD_DISK`, `SGOLD_CHUNKS` | `boardgen.py` | the stock flash layouts and what FW89 puts in them |
| `SGOLD_BOOTCORE_VERSIONS`, `SGOLD_GENERIC_TEMPLATE` | `boardgen.py` | the accepted bootcores; the board an unknown phone starts from |
| `R65_DISPLAY` | `r65_display.py` | display bridge, panel and size |
| `R65_CARD_SLOT`, `R65_BATTERY`, `R65_LIGHT`, `R65_CHARGE` and others | `r65_stock.py` | what each stock does: card, battery calibration, lights, switch-off, charging |

The extractors in `tools/re/` compare `r65_display.py` and `r65_stock.py` with the stocks
(`--check`).

## Tests

`test/host/boardgen/`, run by `scripts/check.sh host` (ctest `boardgen.test_golden`,
`boardgen.test_schema`):

- `test_golden`: for every board, every GPIO equals the bsp's `lib/gen/board_siemens_*.h` (resolved
  through `pmb8876_regs.h`), with no extra names; the panel, card slot and CPU match that header.
  That header has no keys or ADC data, so the key matrix, matrix lines, END key and ADC channels are
  compared with the bsp TOMLs read line by line. Values are read back from a host program compiled
  against the generated files. The flash maps are checked against the tables in doc/architecture.md
  section 4. `board.c` also compiles for the ARM926 with `-Werror`. Each board's descriptor in a
  shared image equals the one of its own image.
- `test_schema`: broken overlays (flash map, block size, roles, panel, DSP mask, ADC, slider,
  stock file systems, unknown keys) are refused with the expected message; the bsp reader's
  inline-table joining, merge, mixins and extends chain; the SGOLD boards' generated files.

fw89img's `board` test also runs boardgen and checks that `flashmap.json` loads exactly like the
TOML.
