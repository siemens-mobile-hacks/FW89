# Writing an EEFULL block the stock's way

## Summary

The owner allowed one write into a kept region (2026-12-18, D130 amended): the Bright 6PLA's
sub-range, **EEFULL block 5436 at +0x12** (u16, little endian), saved when the camp's watch moves
it, as the E71 stock saves it (`eefull_write_field` A0B153DE, through A0C0CAE0;
[gsm-l1-rf-bright6pla.md](gsm-l1-rf-bright6pla.md) fact 26). Nothing else of BCORE, EELITE or
EEFULL is ever written.

EEFULL on the NSG phones (EL71, E71, S68) is two independent 256 KiB partitions. A block is never
changed in place: the stock appends a **new copy** of the whole block below the partition's last
record and marks the old copy obsolete, in an order that leaves a valid copy at every step
(fact 4). FW89 does the same, from the layout in facts 2–5 (which come from the fullflashes and
the emulator trace of the stock, not from the stock's code). It refuses rather than doing the
stock's clean-up when no partition has room (fact 8).

The block format is the NSG layout [battery.md](battery.md) fact 12 describes for EELITE; EEFULL
adds the external data area (fact 5).

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | **Where**: EEFULL is 0x3F40000–0x3FC0000 (512 KiB), two NSG partitions of 256 KiB at 0x3F40000 and 0x3F80000, each with its header "EEFULL" in the last 32 bytes of its fourth 64 KiB block (+0x3FFE0: name, 0xFFFF, two zero bytes, state 0xFFFFFFF0, 16 bytes 0xFF). A block lives in either partition; the stock keeps one valid copy of it across both. | el71, e71, s68 | the three fullflashes; FW89's reader `platform/power/eelite.c` | verified (fullflash) |
| 2 | **An entry**: 32 bytes at a 32-byte boundary. The A half (bytes 0–15) holds four u32: the state, the id − 5000, the stored size (the version byte included) and the external data's watermark (fact 5); the B half (16–31) is all 0xFF. Entries grow down from the partition's size − 64 (the header's 32 bytes and one 32-byte gap above). | el71, e71, s68 | fullflashes; the emulator trace (fact 4) | verified (fullflash, trace) |
| 3 | **States** (the low half-word; the high half stays 0xFFFF): 0xFFFF free, 0xFFFC allocated, 0xFFF0 being written, **0xFFC0 valid**, 0xFF00 obsolete. Each is the last with two more bits cleared, so every change is a program. Readers mask with 0xAAAAAAAA (battery.md fact 12). | el71, e71, s68 | fullflashes; the trace | verified (trace) |
| 4 | **The stock's write order** (one new copy, the trace of the stock E71 v45 in pmb887x-emu with `--trace FLASH*`, 2026-12-18): (1) the new entry's state 0xFFFC by single-word programs (0xFFFC, then 0xFFFF to the high half); (2) the whole entry by a buffered program (state, id − 5000, stored size, watermark, then the B half's 0xFF); (3) state 0xFFF0; (4) the data's segments by buffered programs, split at the 1 KiB program regions, the B halves 0xFF; (5) state **0xFFC0** by a single word; (6) the old copy's state **0xFF00** by a single word. A cut before (5) leaves the old copy the only valid one; between (5) and (6) both are valid. | e71 | the trace (flash 0x3F66900 and the segments below it) | verified (trace) |
| 5 | **The layout of a record**: an entry and, directly below it, the segments of its inline data: the data's bytes 16 to a segment in the A halves, right-aligned to end at the entry. The first byte lies at off = entry − (16 + s + (s & ~15)), moved up to the next 32-byte boundary + 32 when off & 16 (eelite.c `locate()`); the next entry is 32 × (1 + ⌈tail / 16⌉) lower. A block of s ≤ 0x200 bytes is all inline (tail = s). A larger one is **external**: whole KiB in the external data area, which grows up from the partition's start, plus 1 KiB more when s % 1024 > 0x200; its tail inline is s % 1024 when that is ≤ 0x200, else 0. An external entry's +12 is its data's offset; **an inline entry's +12 is the watermark** (the external area's end) when it was written. Checked on the 6 partitions of the EL71, E71 and S68 fullflashes: every +12 equals the watermark the walk computes, and everything from the watermark to the last entry is 0xFF. | el71, e71, s68 | fullflashes (a walk, `tmp/` probe, not kept) | verified (fullflash) |
| 6 | **Where the next copy goes**: below the partition's last record (its frontier), with +12 = the partition's watermark, when the frontier minus the watermark has room for it; a 20-byte block (stored 21) takes 96 bytes. On the E71 v45 **partition 1 (which holds 5436 at +0x1F980) is full** (frontier 0x1F000 = watermark 0x1F000), so the next copy goes into **partition 0** at 0x26900 with +12 0x13400: exactly where the stock wrote its own first record in the trace (flash 0x3F66900, +12 0x13400). | e71 | the E71 fullflash; the trace | verified (trace) |
| 7 | **The stock takes FW89's copy** (2026-12-18): the stock E71 v45 booted in the emulator on a copy of its fullflash carrying a 5436 copy FW89's planner wrote (+0x12 25 → 26, the entry at partition 0 +0x26900) appended its own next record at **+0x268A0** (directly below, one 96-byte step) with the same watermark 0x13400 (flash 0x3F668A0), and left FW89's copy valid (5436 reads 26) and the old one obsolete. So the stock's own walk accepts the record. Whether the stock *used* 26 for R7 was not checked (its R7 isn't in that trace). | e71 | the emulator, `--trace FLASH*` | verified (emulator) |
| 8 | **Not known**: the stock's clean-up when no partition has room (it must copy valid blocks to a fresh partition and erase); which copy the stock takes when a cut left two valid ones (FW89's `eelite.c` takes the lower one in a partition, the first partition's across two); whether the stock ever writes 5436 without a move. FW89 does none of these: it refuses to write when no partition has room (`-ENOSPC`) or when two valid copies exist (`-EINVAL`). | e71 | — | open |
| 9 | **Program regions** (nor-flash.md fact 16, the 0x0200 chips): every program of fact 4 is into A halves and only clears bits, so a region the stock left in control mode stays so. The emulator doesn't model program regions (FW89's host test checks it instead). | el71, e71 | nor-flash.md fact 16; `test_eefull_write` | from FW89 code |
| 10 | **FW89's writer (D130, amended 2026-12-18)**: `platform/power/eefull_write.c` plans the copy from the region as it is (walks both partitions with facts 2–6 and refuses to write when one doesn't fit them, for an external block, a version with bit 7 or two valid copies) and `eefull_apply()` programs it in fact 4's order; `platform/gsm/siegsm_l1hw.c` `l1hw_cal_eefull_write()` (only 5436, +0x12, 2 bytes) holds the data region's lock (EEFULL shares a read-while-write partition with /data) and the flash operation lock, opens the HAL's **EEPROM window** on the new record and the old copy's state word only (`hal_cfi_eeprom_window()`, which also lets the two blocks be unlocked and locked, never erased), programs, closes, then reads the block back: the new bytes, the rest unchanged, the old copy obsolete. SieGSM calls it from `gsm_l1_work()` (its thread) after a move (`l1_subrange_save()`); a failed value isn't retried until the next move. Lines: `telephony: l1 subrange saved eefull 5436 +0x12 = <n>` or `… save of <n> failed <-errno>`. | e71 | `test_eefull_write` (synthetic partitions, the E71's own when FW89_FULLFLASH_E71 is set: the plan is fact 6's), emulator `eefull` (a move saved, the flash changed only there, the next start takes it) | from FW89 code; verified (host, emulator) |

## Open

- FW89's EEFULL reader (`eelite.c`, `tools/eeprom.py`) reads an external block's data as one run
  from its +12. A block whose size leaves an inline tail (s % 1024 ≤ 0x200: 3309, 16385 and 2334
  bytes on the E71) keeps that tail with its entry (fact 5), so the reader gets its last bytes
  wrong. No block FW89 uses is external.
