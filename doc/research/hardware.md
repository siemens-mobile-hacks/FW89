# Hardware

## EL71

Sources: schematic `/workspace/reference/schematic/EL71_schem/TD_Repair_EL71 Diagram
Set_R1.0.pdf` ("Swift Mainboard B2+", Q2620-A5, 2006; facts in [../hw/board-el71.md](../hw/board-el71.md)), the emulator board config
`/workspace/pmb887x-emu/bsp/lib/data/board/siemens-el71.toml` (extends
`include/siemens-sg2-elka.toml`), the Ghidra program /es89/EL71.

| Part | Details |
|---|---|
| Baseband | Infineon PMB8876 (S-GOLD2), V2.1. ARM926EJ-S (ARMv5TE, no FPU, no LDREX/STREX, Jazelle DBX) plus a CEVA TeakLite DSP. Mask ROM revision 0801 on the emulated EL71. |
| Flash | 64 MiB NOR, CFI vendor 0x0020 device 0x8819 = ST M58PR512LE, Intel/ST command set, 256 KiB erase blocks. Read-while-write banks (bank size unverified). Mapped at 0xA0000000. |
| SDRAM | 16 MiB at 0xA8000000 (EBU chip select 1). |
| On-chip memory | 96 KiB SRAM at 0x00080000 (the BROM loads code to 0x82000); 8 KiB ITCM at 0x01000000; boot ROM at 0x00400000. |
| Display | Toshiba JBT6K71 controller, 240x320, on the 8-bit DIF bus, mounted rotated by 180°. Datasheet: `/workspace/pmb887x-emu/new-doc/peripheral_datasheets/` (JBT6K71 v1.42). |
| PMIC | Dialog "Mozart" family at I2C address 0x31. The emulator models a D1094xx revision 0xED; the bsp has a D1601AA header. It also contains the audio amplifiers (I2S2 input, mono/stereo outputs), backlight and LED PWM, vibra, the charger and a windowed watchdog. The register superset shared by Dialog and ST "Twigo" parts is in `/workspace/pmb887x-emu/new-doc/siemens_community_docs/pmb887x-dev_unit_pmic_PASIC.md`. (inference) Detect the part by its ID register, as the stock firmware does. |
| Keypad | Key matrix (`siemens-el71.toml`, lines 46–61). END is wired to the PMIC power key and reaches the keypad as KP_IN0. The slider position comes from a hall sensor on a GPIO. |
| Memory card | TransFlash slot on the MMCI controller (DAT0 only), with an LP3985 regulator switched by MMC_VCC_EN and a card-detect line. |
| Audio | DSP → I2S2 → PMIC DAC and amplifiers. Speaker, earpiece and headset outputs. |
| Bluetooth | TI BRF6150 over HCI on USART1 with PCM on I2S1. The stock firmware's driver calls it PMB8761. Not emulated. |
| Camera | CIF port plus I2C2; sensor unknown. Not emulated. |
| RF | Hitachi HD155153NP transceiver, front-end module, PA, 26 MHz VCXO. Relevant only for a future GSM layer 1. |
| Other | LM2733 boost converter, FDC633 LED flashlight driver, 32 kHz RTC crystal. IrDA, ambient-light and barometer sheets are marked EMPTY. |

## S75 (second v1 phone)

Sources: schematic `/workspace/TgSorted/3-reference/schematics/S75_schem.rar/S75_schematic.PDF`,
identical to `/workspace/reference/schematic/S75_schem/S75_schematic.PDF` (facts in
[../hw/board-s75.md](../hw/board-s75.md)) ("X75 Minos B2", 40 sheets, version 8 of 28.07.2005; text-searchable with `pdftotext`, including
the netlists on sheets 2–3), the board config `siemens-s75.toml` (hardware ID 400), which extends
`include/siemens-sg2-x75.toml`.
Same PMB8876 and DSP mask ROM 0801 as the EL71, but the x75 platform family instead of ELKA.

| Part | Details | Compared with the EL71 |
|---|---|---|
| Flash | Two Intel chips, each 32 MiB: CS0 vendor 0x0089 device 0x880D, CS2 0x0089/0x881C. From the CFI tables in `qemu/hw/block/cfi-flash/parts.c`: 255 blocks of 128 KiB plus 4 parameter blocks of 32 KiB each (at the top of 0x880D, at the bottom of 0x881C), 64-byte write buffer. Read-while-write partitioning is unknown. | One ST chip, 256 KiB blocks |
| SDRAM | 16 MiB on CS1 | same |
| LCD | SSD1286, 132x176. On the phone the panel hangs off an ATI Imageon W2182 multimedia chip, which sits between the SGOLD2's DIF and the display, and between the SGOLD2's I2S2 and the PMIC; the emulator has no W2182 and wires the panel to DIF ([../emu-gaps/2026-12-06-s75-w2182-missing.md](../emu-gaps/2026-12-06-s75-w2182-missing.md)). The bsp has `lib/gen/peripheral/lcd/SSD1286.h` and a validated `unit/lcd/ssd1286.c`; the emulator has a model. | JBT6K71, 240x320 |
| PMIC | D1094xx revision 0xED at 0x31 (same model); its I2S2 receives the DSP output | same |
| Card slot | Yes, an RS-MMC/MMC socket (`SD_SLOT` on MCI, card detect MMC_CD active-low, power through CLKOUT0 = MMC_VCC_EN) | TransFlash; card detect active-high and only while powered; both with the MCI quirk `sync_on_datactrl` |
| Keys | Matrix from the x75 include plus `CAMERA` [3,10] and `PLAY_PAUSE` [4,10] | different matrix |
| RF | HD155153NP | same |
| Bluetooth, camera | Present on the phone, not emulated | same |
| Battery ADC | `M_1` resistor divider 330k/220k (3.7 V nominal in the emulator) | — |

The bsp's DSP audio tests (`unit/dsp/audio/board/siemens/`) cover the EL71, E71 and CX75 but not
the S75, so the S75's audio command sequence is still to be found (spike S0.2).

## S68 (later)

Board config `siemens-s68.toml`, which also extends the ELKA include. Same PMB8876 platform and
PMIC family as the EL71. Differences that matter for FW89:
- LCD is L2F50333T, 132x176, BGR. The bsp has no register header for it; only the emulator model
  exists.
- RF transceiver is HD155165BP.
- There is no camera and no memory card slot. Its emulator board inherits the SD slot from the
  ELKA include anyway (to be reported, see [../emu-gaps/](../emu-gaps/)).
- Different keypad assignments and stock flash layout (see flash-and-boot.md).
- It is the first phone where all media must live in internal flash.

## Platform families

All in `/workspace/pmb887x-emu/bsp/lib/data/board/`. Version 1 covers one phone from each of the
first two families (EL71, S75).

| Family (base include) | Phones | Core | RAM | Screen |
|---|---|---|---|---|
| SGOLD2 ELKA (`siemens-sg2-elka.toml`) | EL71, E71 (adds a TEA5761 FM radio), CL61, M72, S68 | PMB8876 | 16 MiB | 240x320, S68 132x176 |
| SGOLD2 x75 (`siemens-sg2-x75.toml`) | S75, SL75, M81, C81 | PMB8876 | 16 MiB | 132x176 (SSD1286 and others) |
| SGOLD r65 (`siemens-sgl-r65.toml`) | S65, SK65, SL65, C65, CX65, M65, CX70, C72, C75, CF75, ME75 | PMB8875 | 8 MiB | 132x176 and others |
| SGOLD "sirius" (`siemens-sgl-sirius.toml`) | CX75, M75 | PMB8875 | 16 MiB | various |

The PMB8875 has the same ARM926EJ-S core but an older peripheral set and a different DSP mask ROM.
The bsp's register data covers both chips (`lib/data/pmb8875.cfg`, `pmb8876.cfg`).

E-GOLD phones (x55, x60 and earlier) use an Infineon C166-family core and are out of scope
([../decisions.md](../decisions.md) D2).

## Register documentation

No full S-GOLD2 register manual is available (they were under NDA). What exists:
- `/workspace/pmb887x-emu/bsp/lib/data/pmb8876.cfg` and `lib/data/{modules,peripheral,dsp}/*.cfg`:
  the community register descriptions. The bsp's `tools/gen_headers.pl` turns them into
  `lib/gen/*.h`. This is the source FW89 uses ([../decisions.md](../decisions.md) D7).
- `/workspace/ghidra-load/downloads/cpu-EL71.txt`: 32,868 named IO registers for Ghidra.
- `/workspace/pmb887x-emu/bsp/doc/`: module ID dumps and short register notes.
- `/workspace/TgSorted/3-reference/manuals/FFS_specification.zip/pmb7870_*.pdf`: the full PMB7870
  datasheet and its DSP firmware manual. (unverified) The PMB7870 may share IP blocks with the
  S-GOLD2.
- `/workspace/TgSorted/3-reference/docs/ceva-teaklite.pdf`: the TeakLite architecture manual.

Not available anywhere: datasheets for the Dialog PMICs, the L2F50333T and the S1D13732, and the
EL71 camera sensor.
