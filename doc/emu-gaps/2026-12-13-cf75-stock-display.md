# CF75 stock firmware produces black screenshots despite DIF traffic

- Phone: Siemens CF75, CF75v23.bin (SHA-256 prefix 445b2fa47a6c2a78)
- Emulator: /workspace/pmb887x-emu 1c52d6433a, build-fresh/pmb887x-emu,
  QEMU 8d09f959fd, BSP e0a5937
- Found by: SGOLD P0, 2026-12-13
- Status: no longer reproduces on pmb887x-emu 2f6ddc8e2e (2026-12-17): the CF75 stock and FW89 both draw
  128 × 160 frames ([2026-12-17-sgold-130x130-frames-skewed.md](2026-12-17-sgold-130x130-frames-skewed.md))

## What happens

All 17 screenshots across two independent ONLINE starts were entirely black
(132 × 176, all RGB channels zero), including after key events. The stock
firmware ran. It sampled GPIO 52 (DISPLAY_RESET) at PC A07EBA3C and read
KEYPAD_PORT0 at A0895EAC on Enter, Right and End. The second run still
transmitted via DIF_TB (F1B00020 at A0913A8C) at 47.146 guest seconds.
This establishes bus activity, without proving that the main LCD received a
valid frame or that stock believed the flip was open.

A follow-up run used 12 distinct 32 MiB CF75 controls from the local
archives, including the reference above, with 50 seconds before the
same menu walk. All 48 captures were black. All 12 traces had DIF_TB
traffic. Seven recorded seven KEYPAD_PORT0 reads (startup plus the three
presses and releases). The other five logged at most one read. Source
hashes were unchanged. The six additional controls with all seven reads
had SHA-256 prefixes ec76fa184de0b0ee, 7ca9f927b4d27518, 603d9f12f5112e12,
e938405d00245d82, 9ebe9d47f956bffb and dfa9ea26c7ac9b24.

## What should happen

A usable stock control needs a visible startup screen and key feedback.
The pinned CF75 board profile inherits S1D13716 and SSD1286 from
`lib/data/board/include/siemens-sgl-r65.toml`. C75v24 and ME75v22 render
their idle screens and menus on that combination. The correct CF75 panel
variant, flip state and actual hardware response remain unverified.

## Minimal reproducer

From the FW89 root, set `FW89_FULLFLASH_CF75` to the input above. The driver
copies it. Leave the default data cable, SIM and startup scenario in place.

```sh
export PMB887X_EMU=/workspace/pmb887x-emu/build-fresh/pmb887x-emu
E="python3 tools/emu/emu.py"
N=sgold-stock-cf75
$E start "$N" --device siemens-cf75 --flash "$FW89_FULLFLASH_CF75" \
    --trace-io KEYPAD,DIF --trace-time
$E wait "$N" --seconds 40
$E script "$N" tools/emu/scripts/stock-menu.txt tmp/cf75
$E stop "$N"
grep 'KEYPAD_PORT0' "build/run/$N/trace.log"
grep 'DIF_TB' "build/run/$N/trace.log" | tail
```

Check the trace timestamps to confirm that the guest had time to finish startup.
Keep the screenshots and full traces private.

## Effect on FW89

CF75 has no usable visual stock baseline. Keep this profile open and stop its
display qualification here. See the [other stock controls](../hw/sgold-stock.md).
