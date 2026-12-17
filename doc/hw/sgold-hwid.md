# SGOLD hardware check: straps and mobile type

## Summary

Every SGOLD stock reads eight strap pins after setting them up, keeps the low five bits as the
mobile type and refuses to start ("Invalid HW") unless the type is the one its phone requires.
The RF, band and step-up straps (bits 5-7) are stored for the radio but never checked. FW89 does
the same: it sets the pins up as the stock does on every SGOLD build (flash and RAM boot), and a
board matches on the bootcore's model and its stock's mobile type, not on all eight bits. The
types per phone come from `tools/re/stock_hwid.py`, which reads them from the stocks; `--check`
compares them with boardgen's R65 table.

Dumps (SHA-256 prefix): S66 Cingular `c965c3c0dee4e2fe` (Ghidra project `S66`, program
`/s66.bin`, analysed 2026-12-16), and the clean S66v34, S65v58, CX65v50, CX70v56, M65v58,
C75v24, ME75v22, CX75v25, M75v25, SK65v50, EL71v45, S75v52 of
`/workspace/fullflashes/clean-fullflashes`.

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | A raw read of the straps right after reset differs from the stock's: the owner's flashed S66 read `07`, the stock and the RAM boot that sets the pins up `46`. | s66 | owner's handset 2026-12-16 ("Invalid HW: … hwid straps 7"), [sgold-startup.md](sgold-startup.md) physical retry | verified |
| 2 | The stock's strap table has eight 8-byte entries, GPIO 68, 67, 66, 69, 70, 71, 72, 73 (MOB_TYPE1-5, RF_TYPE, BAND_SEL, EXT_STEPUP) with setup value 0100 (input, manual, no pull); a second table with the same pins holds 0500. The bits pack in that order, pin 68 as bit 0. | all SGOLD | S66 `hwid_read_straps` A140C068, table A14FF304 and A14FF344; same tables in every SGOLD dump (`stock_hwid.py`) | from stock code |
| 3 | Before the pins, `hwid_read_straps` takes a halfword at A0080210 (in the stock's firmware area) as the straps when it is neither FFFF nor FFFE. | s66 | A140C090-A140C0AC | from stock code |
| 4 | `hwid_init` (A140BE80, called at A12572CC) stores the mobile type `straps & 0x1F` at record A847AD6C+0x2A, bit 5 as +0x2C (1 set, 2 clear), bit 6 as +0x2D and the hardware ID of `hwid_from_mobile_type` (A140BFB8) at +0x28. The S66 stock stores types 1-3 as 0 and 8-10 as 7; the other SGOLD stocks store the type as it is. | all SGOLD | S66 A140BE80-A140BEF4; writers in each dump (`stock_hwid.py`, `type_folding`) | from stock code |
| 5 | `hwid_check` (A140BF28) stops with "Error HW code" when the straps read FFFF and with "Invalid HW" unless the mobile type is the phone's. | all SGOLD but CX70 | S66 A140BF28-A140BF8C, message A140BFAC | from stock code |
| 6 | The required mobile type per stock: S66 6, S65 6, CX65 0, M65 4, C75 9, ME75 13, CX75 1, M75 2, SK65 15. CX70v56 has no "Invalid HW" check. A board with another value in bits 5-7 starts the stock. | see fact | `stock_hwid.py` on the dumps above (S65 A12535C0, CX65 A12340C8, M65 A1234978, C75 A07DDC4C, ME75 A07DD924, CX75 A0832C50, M75 A0831B30, SK65 A09724AC) | from stock code |
| 7 | S65 and S66 require the same type: the straps cannot tell them apart, the model at A0000210 (bootcore) does. The C65 bsp profile's straps (07) give type 7 and are refused by the S66 stock. | s65, s66 | facts 4-6; bsp `siemens-c65.toml` | from stock code |
| 8 | The SGOLD2 stocks compare their own hardware ID at record +0x28: S75v52 32, EL71v45 40 (FW89's 400 and 408). | s75, el71 | S75v52 A0246100, EL71v45 A056142C | from stock code |

Ghidra names in project `S66`: `hwid_read_straps` A140C068, `hwid_init` A140BE80,
`hwid_from_mobile_type` A140BFB8, `hwid_check` A140BF28, `hwid_get_mobile_type` A140BEF8,
`hwid_get_rf_type` A140BF04, `hwid_get_band_sel` A140BF10.

## Sequence

1. For each of the eight pins: read DATA (the raw value, kept for the report only), set ENAQ,
   write 0100.
2. Wait at least 4 us; read each pin's DATA, wait 4 us, read it again, set ENAQ. Two samples
   that differ stop the start ([sgold-startup.md](sgold-startup.md)).
3. Match: chip, flash dies, bootcore, the model at A0000210, and `straps & 0x1F` equal to the
   phone's type (any type for CX70).

## Open questions

- What the 0500 table is for (after the read, or a later reconfiguration).
- Whether the override at A0080210 is ever set on a shipped phone. FW89's image occupies that
  address, so FW89 always reads the pins.
- Fact 8 maps straps to the stock's ID per firmware; `stock_hwid.py` reports it but does not yet
  check it against the SGOLD2 overlays.
