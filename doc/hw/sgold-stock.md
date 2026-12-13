# SGOLD stock controls

2026-12-13, P0. Eleven of twelve profiles reached a visible idle screen and
responded to keys. CF75 registered keys but its display stayed black. An
alternate M65 image reached the menu after the first failed in SRAM. These are emulator observations.
They do not qualify FW89, backlight levels, physical panels, all keys or
keyboard positions.

## Reference inputs and observations

The driver copied each source before starting the emulator. All sources
were unchanged after the runs. Identify the inputs by the first 16 hex
digits of SHA-256. The S66 reference is the owner's 2026-08-30 Cingular
backup. Use the clean archive for the named versions except the alternate
M65 and M75. Both SK65 profiles use the same 64 MiB image. The others are 32 MiB.
All have BC65 at file offset 0x870, the base model at 0x210 and bootcore
version 0x0200 at 0x200 except C75 and ME75 (0x0202).

| Profile | Input | SHA-256 prefix | Display path | Stock result |
|---|---|---|---|---|
| s66 | Cingular | c965c3c0dee4e2fe | 716/LR | First-start prompts, idle, F1 menu walk |
| s65 | v58 | 1b472c2922276824 | 716/LR | Menu walk |
| cx65 | v50 | 95392af803588dd4 | 716/LR | Menu walk |
| cx70 | v56 | b5febbb693423475 | 716/LR | Menu walk |
| m65 | alternate | 4b9413960756bcd8 | 716/LR | Menu walk |
| c75 | v24 | dff97aed2fc5de7c | 716/SSD | Menu walk |
| cf75 | v23 | 445b2fa47a6c2a78 | 716/SSD | [Black with key and DIF traffic](../emu-gaps/2026-12-13-cf75-stock-display.md) |
| me75 | v22 | c6fd9aaba833e241 | 716/SSD | Menu walk |
| cx75 | v25 | 5b8c2400e73d14f9 | 732/PCF | Menu walk |
| m75 | M75.bin | 81f0bdcb4d5c9bf3 | 732/SSD | Menu walk |
| sk65 | v50 | 565caf75113fdf7a | Direct/LR | Menu walk |
| sk65ru | v50 | 565caf75113fdf7a | Direct/LR | Menu walk |

A menu walk starts at idle. Keypad Enter opens the icon grid with Messages
selected, Right selects Organiser, End returns to idle. The images were
132 × 176, upright and legible. Wait for idle before starting the walk.
In particular, the initial branding screen can linger past 20 guest seconds.

On the Cingular S66, dismiss the initial address-book prompts with End
until the idle softkeys appear. F1 (Menu) opens the grid at MEdia Net,
Right selects IM, and End returns to idle. Keypad Enter from idle launched
the browser on this image.

The display path column records BSP e0a5937 configuration. Under
`lib/data/board/`, `include/siemens-sgl-r65.toml` connects DIF through
S1D13716 (716) and `include/siemens-sgl-sirius.toml` through S1D13732
(732). Both default to SSD1286 (SSD), inherited by C75, CF75, ME75 and M75.
The S65 (also S66), CX65, CX70 and M65 overrides select LR38826 (LR).
CX75 selects PCF8882 (PCF). SK65 and its RU variant use direct DIF and
LR38826. No physical panel ID was measured.

## Observed inputs

PCs are hexadecimal stock instruction addresses in the corresponding
images. The first GPIO reads of HW_DET inputs sampled DATA (bit 9) in the
following order. A dash means no corresponding named reading in the trace.

| Input | MOB_TYPE1 | 2 | 3 | 4 | 5 | RF_TYPE | BAND_SEL | EXT_STEPUP |
|---|---|---|---|---|---|---|---|---|
| Pin | 68 | 67 | 66 | 69 | 70 | 71 | 72 | 73 |
| Address relative to F4300000 | 130 | 12C | 128 | 134 | 138 | 13C | 140 | 144 |

| Profile | Input bits in table order | GPIO read PC | Key press read PC |
|---|---|---|---|
| s66 | 01100010 | A100A044 | A11D4DB4 |
| s65 | 01100000 | A125D62C | A12AD488 |
| cx65 | 00000000 | A123A8E4 | A1272910 |
| cx70 | 00000100 | A11693B0 | A11AD208 |
| m65 (alternate) | 00100000 | A123A32C | A1272358 |
| c75 | 10010000 | A07E4510 | A088CE7C |
| cf75 | 01010000 | A07EBA3C | A0895EAC |
| me75 | 10110000 | A07E41E8 | A088C3EC |
| cx75 | 1000000- | A0A939AC | A0ACD230 |
| m75 (alternate) | 0100000- | A0A8F174 | A0AC8B44 |
| sk65, sk65ru | 1111---- | A0979264 | Expander |

S66 and S65 differ at BAND_SEL. On S66 the same inputs were read again
at A100A320. DIF_CLC (F1B00000) was enabled at A0B311B4 at 0.6515 s
and the first DIF_TB (F1B00020) write occurred at A0B30E38 at 0.6521 s.

For each numeric keypad PC above, KEYPAD_PORT0 (F4D00018) read FBFFFFFF
on keypad Enter, F7FFFFFF on Right, FDFDFDFD on End and FFFFFFFF on
release. S66 also read FFFFEFFF on F1 and sampled releases at A11D4CA8.
SK65 uses the I²C keypad expander at 0x51 per `siemens-sk65.toml`.
The I²C trace shows read address A3 written at A09E017C to I2C_RTB
(F4800018). The common navigation keys worked on both layouts. This
does not test layout-specific QWERTY contacts.

## Inputs that stopped in SRAM

M65v58 (bdd9420d57ab6026) and clean M75v25 (cb46d7f4beb52a73) have FF FF FF FF at file
offset 0x8003C. All profiles reaching the keypad had CJKT there, including
the alternate M75. This is a correlation. No dump was patched to test it.
Both failures read SCU_CHIPID F4400060 = 00001A05 and showed a black screen
with no KEYPAD_PORT0 reads. The late GPIO 62 (F4300118) writes alternated
0500 and 0700 at about 1 ms intervals.

| Input | CHIPID PC | Late watchdog write PC | Sampled PC at stop | Last observed toggle |
|---|---|---|---|---|
| M65v58 | A0003068 | 00088D48 | 00088D98 | 28.597 s |
| M75v25 | A0003098 | 00088F10 | 000864E0 | 28.554 s |

The alternate M65 control in the local fullflash archive has CJKT at
8003C. At 43.93 guest seconds Enter opened Messages. Right selected
Organiser and End returned to idle. The BSP profile siemens-m65.toml
labels the observed strap combination HWID 321. The two successful
alternates show that the initial failures alone do not establish an
emulator defect.

## Reproduction

Use pmb887x-emu 1c52d6433a (build-fresh, QEMU 8d09f959fd), default ONLINE,
data cable and virtual SIM. Set `model` to the profile spelling above and
`base` to the corresponding source. Leave the driver's flash copy read-only.
Keep all stock screenshots private.

```sh
export PMB887X_EMU=/workspace/pmb887x-emu/build-fresh/pmb887x-emu
E="python3 tools/emu/emu.py"
N=sgold-stock-$model
$E start "$N" --device "siemens-$model" --flash "$base" \
    --trace-io KEYPAD,GPIO,SCU --trace-time
$E wait "$N" --seconds 40
$E shot "$N" "tmp/$N.png"
# Once idle on a menu-walk profile
$E script "$N" tools/emu/scripts/stock-menu.txt "tmp/$N"
$E stop "$N"
```

Judge progress from the screenshots and guest timestamps in
`build/run/$N/trace.log`. For the separate bus traces replace the channel
list with `KEYPAD,DIF` on S66 or CF75, or `KEYPAD,I2C` on SK65.
For the recorded key samples use 220 ms holds (e.g. `$E key "$N" right:220`).
