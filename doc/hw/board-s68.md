# S68 board (stock firmware, emulator traces and the service schematic)

## Summary

What FW89 needs to know to run on the BenQ-Siemens S68, the third phone ([../decisions.md](../decisions.md)
D2, D69). The S68 is an ELKA phone like the EL71: the same flash chip, bootcore, kept regions,
EBU sequence (but for its burst timing), PMIC and direct DIF panel path. What sets it apart:

- **The panel** is an Epson L2F50333T at 132x176, the S75's size, with a command set of its own
  (MIPI-like: CASET, PASET, RAMWR, MADCTL, COLMOD) and the stock firmware's own set-up tables
  (facts 5–11).
- **No memory card slot.** The bsp's ELKA include still gives the S68 an `SD_SLOT`
  ([../emu-gaps/2026-12-06-s68-sd-slot.md](../emu-gaps/2026-12-06-s68-sd-slot.md)); FW89's board
  overlay says `[card] slot = false` and never probes a card (fact 18).
- **Its software is the S75's generation on ELKA hardware:** the DSP startup stream is byte for
  byte the S75's (fact 17) and its FFS drive table has the S75's id counts, while the FFS volumes
  are in the ELKA layout (fact 3).

Facts 1–18 come from the stock S68v52 firmware: its bytes, and traces of it in pmb887x-emu
(`--device siemens-s68`); fact 19 is FW89's answer to the emulator's card slot. The schematic
facts (20 onwards) come from the service schematic.

## Sources

- Stock firmware: `/workspace/es89/S68v52.bin` (SHA-256 e4294886…5a514, model record "S68" at
  0x8FC70) and `S68v52_en.bin` (the same firmware with another language pack; every address
  below is the same in both). Never copied into the repo.
- Emulator traces of the stock firmware, 2026-12-10, pmb887x-emu `--device siemens-s68`, with
  `tools/emu/emu.py start … --flash /workspace/es89/S68v52.bin --trace-time` and:
  T-IO `--trace-io DIF,PMIC,GPIO` (25 s, to the idle screen); T-LCD `--trace-log LCD0` (6 s);
  T-DMA `--trace-io DMAC,SCU` (4 s); T-EBU `--trace-io EBU` (2 s); T-FLASH `--trace-log 'FLASH*'`
  (2 s); RAM-20 a `pmemsave` of the 16 MiB SDRAM at 20 s (the idle screen).
- `tools/fw89img/fw89img inspect` (the stock partition table through `@sie-js/fw`), the sieffs
  image tool `build/tools/mksieffs` (`info`, `ls`, on a copy) and a scan for DSP stream record
  chains as `dsp_stream_search()` does it.
- The bsp: `third_party/bsp/lib/data/board/siemens-s68.toml`, which extends
  `include/siemens-sg2-elka.toml`.
- Service schematic `/workspace/reference/schematic/S68_schem/TD_Repair_S68 Diagram Set_R1.0.pdf`
  and the service manuals in `/workspace/pmb887x-emu/new-doc/siemens_service_docs/S68 (Polaris)/`
  (facts 20 onwards; reference only, never copied into the repo).

Confidence levels as in [README.md](README.md); *schematic* as in [board-el71.md](board-el71.md).

## Facts

### Flash, boot and file system

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | One 64 MiB flash with 256 KiB blocks on CS0, the bsp's ELKA `FLASH0` (CFI 0x0020/0x8819, ST M58PR512LE); bootcore "BC85" v0300 at the EL71's offsets (name at 0xC70, version at 0x1200); kept regions BCORE A0000000 (256 KiB), EELITE A0040000 (256 KiB), EEFULL A3F40000 (512 KiB), as on the EL71. The stock firmware's slot entry is A0090000 (the pointer at 0x38), with `CJKT` at 0x3C. | s68 | `fw89img inspect`; bsp `siemens-sg2-elka.toml` `[peripheral.FLASH0]` | verified (emulator) |
| 2 | **EBU:** the stock S68 writes the EL71's EBU sequence (doc/hw/boot-handover.assets/ebu-writes-el71.txt, 150 writes, same order and values) except two values of the burst set-up: BUSAP0 = **0x8D221222** (EL71 0x8CE11222) and BFCON = **0x00004D43** (EL71 0x00004D03: adds EBSE0). The flash's read configuration register is programmed with **0x2803** (EL71 0x5003). | s68 | T-EBU (1073 EBU writes, the first 150 compared); T-FLASH (`program read configuration register: 2803` at 0.1204 s) | verified (emulator) |
| 3 | **Stock partitions:** FFS_2 A1C00000 (5.75 MiB, 23 blocks), FFS_0 A21C0000 (26.75 MiB, 107 blocks = the bootcore descriptor's 0x6B), FFS_1 A3C80000 (2.5 MiB, 10 blocks), EXIT A3FC0000. All three volumes are in the **ELKA** layout (sieffs reads them with `ELKA`, not with `SGOLD2`): FFS_0 12,094 records (2048-byte pieces), FFS_1 475 (2048), FFS_2 2,132 (4096). The FFS drive table at A03D3530 gives the **S75's** id counts: FFS_0 0xFFFA, FFS_1 0xC00, FFS_2 0x1800 (EL71 0xC400, 0x3000, 0x2000). | s68 | `fw89img inspect`; `mksieffs … ELKA FFS_n … info` and `ls` on a copy; drive table entries (drive letter, name, ACount 1, ASize, piece size) read at A03D3530 (EL71v45 A0823614, S75v40 A040E408) | verified (host tool) |
| 4 | **Hardware ID 404:** the bsp straps only HW_DET_MOB_TYPE3 high (`# HWID 404`); FW89's bare first light reads `hwid=404` in the emulator and the stock firmware runs on those straps. | s68 | bsp `siemens-s68.toml` `[gpio.inputs]`; `test/emu/bare_hello.py --board s68` | verified (emulator) |

### Display: L2F50333T on the DIF

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 5 | **DIF set-up** as on the EL71 ([display.md](display.md) facts 1–4): pins at 0.835 s (PCs A018DF1C–A018DF34; CD, CS1, WR, RD ALT0 with DATA high, D0–D7 ALT0, D1–D7 with pull-down), CLC RMC 1, TXFIFO_CFG **0x00010203** (TXBS 8 words, as the EL71), PERREG parallel, CSREG 1x8BIT, PBCCON 0, set-up timing LCDTIM1 0x00030500, LCDTIM2 0x04020501 (PC A0282720, 0.9009 s). | s68 | T-IO | from stock code (trace) |
| 6 | **Bus timing for panel access:** LCDTIM1 **0x00010600**, LCDTIM2 **0x05010602** (EL71 0x400/0x02000400, S75 0x1000/0x08010900), written before every command batch and frame (PC A0282C94). Commands: CSREG 0x13 (CS1 \| CD \| 1x8BIT) for the command byte, 0x12 for each parameter byte, RUNCTRL toggled around each change. | s68 | T-IO (0.9037 s, 0.9163 s, every frame) | from stock code (trace) |
| 7 | **Panel reset:** DIF_RESET1 (GPIO 27) manual output low at 0.9037 s (PC A030C8DC), released at 0.9147 s (11 ms; PC A01D1E34); the first command follows 1.6 ms later. | s68 | T-IO, T-LCD | from stock code (trace) |
| 8 | **Initialisation**, all at 0.9163 s (PCs A030C9E4 onwards, the parameter tables written from A030CA78–A030CB38): DISCTL 0xB0 with 15 parameter bytes; the gray-scale tables 0xB1, 0xB2 (60 bytes each, non-zero), 0xBA and 0xBF (60 zero bytes each); RGBSET 0x2D with 128 bytes (32 red levels 0x00, 0x02 … 0x3C, 0x3F; 64 green 0x00–0x3F; 32 blue as red); MADCTL 0x36 = **0x09**; GAMSET 0x26 = 0x01; IFMOD 0xC2 = 0x00; COLMOD 0x3A = **0x05** (16-bit RGB565); CASET 0x2A = 0, 0x83 (columns 0–131); PASET 0x2B = 0, 0xAF (rows 0–175); then **SLPOUT 0x11**. The exact parameter bytes are in the trace (T-LCD) and are sent unchanged by FW89's driver. | s68 | T-LCD; T-IO | from stock code (trace) |
| 9 | **Contrast:** VOLCNT 0xBE = 0x9D three times, 23 ms apart (0.961, 0.984, 1.007 s), after SLPOUT. | s68 | T-LCD | from stock code (trace) |
| 10 | **Frames:** every update sends COLMOD 0x05, CASET, PASET (the window, inclusive, high byte first), RAMWR 0x2C, then the pixels. **DISPON 0x29** comes only after several frames, at 5.91 s, between two updates. No panel read (RDDID and the like) appears in the trace. | s68 | T-LCD (frames at 1.077, 3.227, 5.421 … s) | from stock code (trace) |
| 11 | **Pixel DMA** as on the EL71 ([display.md](display.md) facts 9–11): CSREG 0x72 with the byte-swapping bit map; DMA channel 1 CONTROL **0x9F491000** (SB 4, DB 8), CONFIG 0xE900 then 0xE901, destination DIF_TXD (PCs A01FA45C–A01FA49C, A018D6D0–A018DB34); TPS_CTRL packets of **0xFFF** words, 0xFFF, 0xD62 for a full frame (11,616 words, the S75's sizes), smaller ones (0xCDE, 0x39C, 0xA08) for partial updates. | s68 | T-IO; T-DMA | from stock code (trace) |
| 12 | In the emulator's model (`qemu/hw/lcd/l2f50333t`), MADCTL bit 0 turns the picture by 180 degrees and bit 3 selects BGR; with the stock's 0x09 and the board's rotation 180 the stock idle screen shows upright. | s68 | pmb887x-emu `l2f50333t.c` (`l2f50333t_update_state`); stock screenshot at 25 s | verified (emulator) |

### Lights

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 13 | **Rest state of the ELKA LED pins:** GPIO 17 (`LIGHT_PWM3` in the bsp) and GPIO 112 (`LED_FL_TRIG`) manual output low at 0.135 s (PC A018DE24); GPIO 63 (`LED_FL_EN`) is never written in 25 s; GPIO 43 (`LED_FL_OFF`, T_OUT0) becomes ALT0 (timer output) at 1.100 s (PC A018DF34). FW89 sets 17 and 112 low and 43 low in `hal_light_init()` and leaves 63 alone. | s68 | T-IO | from stock code (trace) |
| 14 | **Backlight PMIC values** in the first 25 s: LIGHT_ENABLE 0x07 and 0x05, LIGHT_CONTROL 0x3A and 0x3E, LIGHT_PWM1 and LIGHT_PWM2 0x00, 0x28, 0x40: the EL71's values. | s68 | T-IO (PMIC) | from stock code (trace) |

### PMIC and audio

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 15 | **PMIC writes of the stock boot** (25 s, to the idle screen; D1094XX at 0x31): IRQ masks 0x0A/0x40; SUPPLY_ENABLE_1 0x0D then 0x1D; SUPPLY_ENABLE_2 0x09; SUPPLY_MODE 0x06; RF_ENABLE 0x00/0x01/0x03; RF_VOLTAGE 0x12/0x1A; POWER 0x10; CHARGE_CONTROL 0x00/0x08; the audio block cleared, then the switch-on melody: SAMPLE_RATE 0x60, I2S_RX_CONTROL 0x72, DAC_CONTROL 0x72, MONO_CONTROL 0x02 (I2S to the loudspeaker, as the EL71), AMPLIFIER_GAIN_4_5 0x92 then 0xB9; MONO_CONTROL 0x04 (RINGIN) with GAIN_0 0x1C and 0x24; SWITCH_MUX_4 0x03; OUTPORT_CONTROL 0x02. The full list is `tmp/`-only output of the trace; [pmic-stock-writes.md](pmic-stock-writes.md) has the EL71 and S75 tables it is compared against. | s68 | T-IO (PMIC) | from stock code (trace) |

### Battery

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 16 | The stock S68 holds the same battery curve descriptors as the EL71 and S75 ([battery.md](battery.md) facts 15–16; flash A03FCD88 onwards) and, in the emulator, picks idle descriptor A03FCF54 and loaded A03FCF2C (pointers at RAM A8D03784 and A8D03788, the S75's addresses). Idle: 3205→1000, 3407→988, 3509→976, 3632→951, 3672→939, 3684→927, 3703→866, 3730→817, 3767→707, 3786→598, 3810→500, 3861→402, 3967→207, 4015→146, 4064→122, 4150→0 (RAM A8E85738). Loaded: the S75's 3129→1000 … 4028→0 (17 points). | s68 | RAM-20; flash descriptors (count and RAM pointer at +0x24/+0x28) | verified (emulated) |
| 17 | **Cut-off defaults** from the battery parameter block A03E05CC (pointer at RAM A8D0379C): idle **3485 mV** (+0x36), loaded 3345 mV (+0x38); limits idle 3245–4050 (+0x2A/+0x2C), loaded 3180–3640 (+0x2E/+0x30). Adapted in the emulator: 3529 and 3388 mV (RAM A8D03798). | s68 | RAM-20; flash A03E05CC | verified (emulated) |

### DSP

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 18 | The 0801 DSP startup stream is at **0xA0DBD9C4** in S68v52 and S68v52_en: 36 records, 14,752 bytes, BRANCH P:0020, SHA-256 c7e5cd6a…49977b, **byte for byte the S75's** ([dsp-boot.md](dsp-boot.md)). The scan of the fw area finds no other chain. Which command values the stock S68 player sends (the EL71's or the S75's personality) is not traced yet; FW89 uses the S75's with it. | s68 | scan of 0xA0080000 + 15 MiB for PLOAD P:0000 chains (as `dsp_stream_search()`), the same scan finding the EL71's at 0xA0C83C18 | verified (host scan) |

### Memory card

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 19 | The emulator gives the S68 a card slot (`sd-slot` with detect on MMC_CD) because the bsp's ELKA include defines one ([../emu-gaps/2026-12-06-s68-sd-slot.md](../emu-gaps/2026-12-06-s68-sd-slot.md)). FW89's S68 overlay has `[card] slot = false`: `FW89_BOARD_HAS_CARD` 0, no `CONFIG_FW89_HAVE_CARD`, `sd_init()` returns `-ENODEV`, no `/dev/mmcsd0`, and storaged reports `no card`. | s68 | `boards/s68.toml`; `tools/boardgen/overlay.py` | verified (emulator) |

## Open questions

- Which DSP personality the stock S68's player follows (fact 18): a trace of the stock player
  (MP3 from FFS_0) would show its DCONF values.
- Whether the real panel needs DISPON before the first frame (fact 10): the stock sends it late;
  FW89 follows the stock order but sends it once its first frame is out.
