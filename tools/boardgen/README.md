# boardgen

Turns a FW89 board overlay (`boards/<board>.toml`) plus its bsp board into C tables, a NuttX
defconfig fragment and `flashmap.json` (task T1.2, architecture section 3). Python 3.11 or newer,
standard library only.

```sh
python3 tools/boardgen/boardgen.py --board el71 --out build/el71/gen
python3 tools/boardgen/boardgen.py --board s75 --check        # check only, write nothing
```

Options: `--boards DIR` (default `boards/`), `--bsp-data DIR` (default the submodule's
`third_party/bsp/lib/data`). Errors print `boardgen: error: <file>: <message>` and exit 1. Files
whose contents haven't changed are not rewritten, so their timestamps stay.

## What it reads

- **The overlay** `boards/<board>.toml`. The board name is 1–8 of `a-z 0-9 _` (it goes into the
  image header and C macro names).
- **The bsp board** it names, from `third_party/bsp/lib/data/board/`, with its `extends` chain
  resolved as the bsp's `Sie::BoardMetadata` does: tables merge key by key, arrays of tables are
  concatenated, other values in a later file replace earlier ones. The bsp's multi-line inline
  tables (TOML 1.1) are joined first, since `tomllib` reads TOML 1.0.
- **The CPU's GPIO numbers** from `lib/data/<cpu>.cfg` (`.gpio` lines), and the board's GPIO
  names from its `[gpio.aliases]`, as the bsp's `gen_headers.pl` resolves them.
- **The flash chips' geometry** from the bsp's CFI dumps, `lib/data/cfi/<vid>-<pid>.hex`, for each
  `cfi-flash` peripheral.

Nothing in the submodule is written or run.

## Overlay keys

The keys fw89img reads (`[flash]`, `[[flash.region]]`, `[bootcore]`, `[dsp]` mask, stream and
hashes, `hardware_id`) are described in [../fw89img/README.md](../fw89img/README.md#board-files).
boardgen adds:

```toml
bsp = "siemens-el71"       # the bsp board (third_party/bsp/lib/data/board/<bsp>.toml)
hardware_id = 407          # optional; T1.3 sets it

[dsp]
personality = "el71-0801"  # the DSP command sequence for the stream (architecture section 6)

[panel]
driver = "jbt6k71"         # jbt6k71 or ssd1286; must be the bsp's LCD0 type
backlight = "pmic"
width = 240                # optional when the bsp's LCD0 gives them; must agree if both do
height = 320
rotation = 180             # optional, default the bsp's or 0

[adc]
battery = "M_1"            # the bsp [analog] channel of the battery; must be a resistor_divider

[keys]                     # role = the bsp's key name (matrix or END_KEY)
soft_left = "SOFT_LEFT"    # required: soft_left, soft_right, center, up, down, left, right,
app_switcher = "PTT"       #   end, app_switcher, play_pause, volume_up, volume_down
camera = "CAMERA"          # optional: send, camera, music

[slider]                   # optional: the slider's position switches, by GPIO name
gpio = ["OPEN_CLOSE_SW1", "OPEN_CLOSE_SW2"]

[card]                     # required when the bsp board has an SD_SLOT, refused otherwise
detect = "high"            # MMC_CD's level with a card: "high" or "low"
detect_needs_power = true  # the level is valid only while MMC_VCC_EN powers the card
# or, for a phone without a slot whose bsp board still has an SD_SLOT (the S68):
# slot = false             # alone in [card]; FW89_BOARD_HAS_CARD 0

[battery]                  # required: the gauge (doc/hw/battery.md facts 15-19)
curve = [[3398, 1000], [3590, 970], [4141, 0]]  # [mV, used capacity per mille], rising in mV,
cutoff_mv = 3480           #   used falling to 0; the battery is empty at cutoff_mv
start_min_mv = 3200        # a normal start needs more (doc/hw/charging.md fact 23)
```

Unknown keys are refused, so typos don't go unnoticed.

## Checks

On top of fw89img's flash-map rules (no gaps or overlaps, regions aligned to `block`, the map
covers the flash, BCORE/EELITE/EEFULL kept, exactly one fw/stock/crashlog/apps/data, fw at
base + 0x80000, apps within 32 MiB of fw, at most 10 regions):

- `[flash] size` is the sum of the bsp's flash chips and `block` is their largest erase block
  (256 KiB on the EL71's M58PR512LE, 128 KiB on the S75's Intel chips, whose four 32 KiB
  parameter blocks fall inside the data region);
- `dsp.mask` is the bsp's `[dsp] rom_version`; accepted hashes need a stream address;
- the panel driver is the bsp's LCD0 type, the size is known, the rotation a multiple of 90;
- every required key role is set, names a key the board has, and no key has two roles;
- every bsp key has a FW89 key code, uses matrix lines the board has, and the digits, `*` and `#`
  exist; the END key's line resolves (through the PMIC's `ON_OFF_OUT`);
- the battery channel exists and is a divider; slider GPIO names resolve;
- `[card]` is given exactly when the bsp board has an `SD_SLOT`, and `MMC_CD` and `MMC_VCC_EN`
  resolve, unless it is `slot = false` alone;
- `[battery]`: 2-32 points, mV rising, used capacity (0-1000) never rising and ending at 0, the
  cut-off at most the last point's mV.

## Outputs (`--out DIR`)

| File | Contents |
|---|---|
| `board.h` | `FW89_BOARD_*` facts (id, bsp, CPU, hardware ID, RAM size, card slot, panel id and size, backlight, PMIC type, I2C address and revision, DSP ROM and personality); `FW89_GPIO_<name>` for every bsp GPIO name; `enum fw89_key` and `FW89_KEY_ROLE_*`; the key-matrix, ADC, slider and flash-map declarations; `FW89_BOARD_CARD_CD_ACTIVE_HIGH` and `FW89_BOARD_CARD_CD_NEEDS_POWER` from `[card]`; `FW89_BOARD_BATTERY_*` and `fw89_board_battery_curve[]` from `[battery]`; `FW89_FLASH_*` for the base, size, block, map version and the fw/stock/crashlog/apps/data regions |
| `board.c` | the tables: `fw89_board_kp_out`/`kp_in` (CPU pin of each matrix line, `FW89_KP_PIN_GND` for a line tied to ground), `fw89_board_keys` (key code, out line, in line), `fw89_board_slider_gpio`, `fw89_board_adc` (channel, type, r1, r2, value), `fw89_board_regions` (name, header id, kept, start, size) |
| `defconfig.fragment` | `CONFIG_RAM_SIZE` and `CONFIG_FW89_*` board options (board, hardware ID, panel, DSP personality, flash block, data and crashlog regions, card, slider), to be declared by FW89's NuttX board Kconfig |
| `flashmap.json` | fw89img's board data: the board file's keys with decimal integers, plus `"format": 1`, `"board"`, `"bsp"` and the source files. `fw89img --flashmap FILE` reads it |

**Key codes** are the same on every board: `KEY_NAMES` in `overlay.py`, numbered from 1, with
`FW89_KEY_NONE` = 0. They become part of the SDK, so new names are only ever appended.

**ADC values:** a divider is input -[r1]- ADC -[r2]- GND. `value` is the bsp's emulated input: the
resistance in ohms for a resistor channel, the input voltage in mV for a divider or a voltage
channel. Firmware must not treat it as a calibration.

## Tests

`test/host/boardgen/`, run by `scripts/check.sh host` (ctest `boardgen.test_golden`,
`boardgen.test_schema`):

- `test_golden`: for both boards, every GPIO equals the bsp's `lib/gen/board_siemens_*.h` (resolved
  through `pmb8876_regs.h`), with no extra names; the panel, card slot and CPU match that header.
  That header has no keys or ADC data, so the key matrix, matrix lines, END key and ADC channels
  are compared with the bsp TOMLs read line by line. Values are read back from a host program
  compiled against the generated files. The flash maps are checked against the tables in
  doc/architecture.md section 4. `board.c` also compiles for the ARM926 with `-Werror`.
- `test_schema`: broken overlays (flash map, block size, roles, panel, DSP mask, ADC, slider,
  unknown keys) are refused with the expected message; the bsp reader's inline-table joining,
  merge and extends chain.

fw89img's `board` test also runs boardgen and checks that `flashmap.json` loads exactly like the
TOML.
