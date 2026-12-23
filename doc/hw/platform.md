# Platform: chips, memory map and phone families

The baseband chips FW89 runs on, their on-chip memory, how the Siemens/BenQ phones group into board
families, and where the register descriptions come from. The four PMB8876 boards FW89 supports have
documents of their own: [EL71](board-el71.md), [E71](board-e71.md), [S75](board-s75.md),
[S68](board-s68.md). The PMB8875 phones are in [../sgold-port.md](../sgold-port.md).

"hwdb" is the hardware database submodule, `third_party/hwdb`.

## Chips

| | S-GOLD2 (PMB8876) | S-GOLD (PMB8875) |
|---|---|---|
| CPU | ARM926EJ-S: ARMv5TE with Jazelle, no FPU, no LDREX/STREX | the same core, an older peripheral set |
| DSP | CEVA TeakLite, mask ROM 0801 | TeakLite, mask ROM 0602 |
| hwdb | `soc/pmb887x/pmb8876.cfg` | `soc/pmb887x/pmb8875.cfg` |

FW89's PMB8876 phones, by chip and memory:

| | EL71 | E71 | S75 | S68 |
|---|---|---|---|---|
| Family | ELKA | ELKA | x75 | ELKA |
| Hardware ID | 408 | 413 | 400 | 404 |
| Flash ([flash-chips.md](flash-chips.md)) | 64 MiB, one die | 64 MiB, one die | 64 MiB, two dies | 64 MiB, one or two dies |
| SDRAM | 16 MiB | 16 MiB | 16 MiB | 16 MiB |
| Panel | JBT6K71, 240x320 | JBT6K71, 240x320 | SSD1286, LR38826A or PCF8882, 132x176 | L2F50333T, 132x176 |
| Panel and I2S path | direct | direct | through an ATI W2182 | direct |
| Card | TransFlash | TransFlash | RS-MMC/MMC | none |
| RF transceiver | HD155153NP | Bright 6PLA | HD155153NP | HD155165BP |
| Bluetooth | BRF6150 | BRF6150 | BRF6150 | BRF6150 |
| Camera | yes | yes | yes, behind the W2182 | none |

All four have a Dialog D1094 "Mozart" or compatible ST PMIC at I2C address 0x31
([pmic.md](pmic.md)). It also holds the audio amplifiers, the light and vibration outputs, the
charger and a windowed watchdog.

## Memory map (PMB8876)

| Address | Size | What |
|---|---|---|
| 0x00080000 | 96 KiB | SRAM; the boot ROM loads code to 0x82000 |
| 0x00400000 | – | boot ROM |
| 0x01000000 | 8 KiB | ITCM |
| 0xA0000000 | 64 MiB | NOR flash, chip select 0; a second die is on chip select 2 at 0xA2000000 |
| 0xA8000000 | 16 MiB | SDRAM, chip select 1 |
| 0xF0000000 and up | | peripherals |

What FW89 puts where is in [../architecture.md](../architecture.md#memory-map-at-run-time).

## Families

The board data is in hwdb's `board/siemens-*.toml`; each file extends its family's include.

| Family (include) | Phones | Chip | SDRAM |
|---|---|---|---|
| ELKA (`siemens-sg2-elka.toml`) | EL71, E71, S68, CL61, M72 | PMB8876 | 16 MiB |
| x75 (`siemens-sg2-x75.toml`) | S75, SL75, C81, M81 | PMB8876 | 16 MiB |
| r65 (`siemens-sgl-r65.toml`) | S65, S66, SL65, C65, CX65, M65, CX70, C72, C75, CF75, ME75 | PMB8875 | 8 MiB |
| sirius (`siemens-sgl-sirius.toml`) | CX75, M75 | PMB8875 | 16 MiB |
| SK65 (own board file) | SK65, SK65 RU | PMB8875 | 16 MiB |

E-GOLD phones (x55, x60 and earlier) have a C166 core and are out of scope
([../decisions.md](../decisions.md) D2).

## PMB8876 phones without a port

From the service schematics ([schematics.md](schematics.md)); "not checked" means that nobody has
read that sheet. The PMIC family, the LM2733 boost gating, the 330k/220k battery divider and the
`SERIAL_EN` switch are those of the EL71 and S75 on every set except the E71's, whose boost is the
PMIC's own ([board-e71.md](board-e71.md)).

| | SL75 | C81 |
|---|---|---|
| Hardware ID (hwdb) | 411 | 412 |
| Slider | yes: OPEN_CLOSE_SW1 on DIF_HD, SW2 on MMCI_DAT1, as on the EL71 | not checked |
| Panel and I2S path | through a W2182, as on the S75 | through a W2182 |
| Card slot | none: FCDP_RB unconnected, no MMC sheet | not checked |
| Flash chip selects | CS0, CS2 and CS3 in hwdb | not checked |
| Other | PMIC SSC port wired, as on the S75 | BRF6150; LM2770 for the W2182 |

M81 is 405, CL61 407 and M72 415 in hwdb. The set has no schematic of these three.

## Register documentation

No full S-GOLD2 register manual is available. What exists:

- **hwdb** (`soc/`, `ip/`, `chip/`, `dsp/`): the community's register descriptions, from which
  FW89's register headers and the emulator's tables are generated (D7).
- **The bsp's `unit/` tests** (`third_party/bsp`), validated on real phones.
- `/workspace/ghidra-load/downloads/cpu-EL71.txt`: 32,868 named IO registers for Ghidra.
- `/workspace/pmb887x-emu/new-doc/`: datasheets of external chips (JBT6K71 and others), flash
  datasheets, service documents and the community's notes, among them
  `siemens_community_docs/pmb887x-dev_unit_pmic_PASIC.md`, the register superset of the Dialog and
  ST PMICs.
- `/workspace/TgSorted/3-reference/manuals/FFS_specification.zip`, `pmb7870_*.pdf`: the PMB7870's
  datasheet and DSP firmware manual. That it shares IP blocks with the S-GOLD2 is unverified.
- `/workspace/TgSorted/3-reference/docs/ceva-teaklite.pdf`: the TeakLite architecture.

Not found: datasheets for the Dialog PMICs, the L2F50333T and the S1D13732.
