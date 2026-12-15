# T-exit-crashlog: crash records in the stock's EXIT format (siesexit)

Status: done 2026-12-15 (siesexit, D101 amended, logs_test.py on el71/s75/s68), uncommitted in FW89. Facts: [../hw/exit-crashlog.md](../hw/exit-crashlog.md) (facts 1–20 are
the source for every format rule below; addresses there).

## Goal

FW89 writes its crashes and power-offs into the EXIT block the way the stock does (kind 3 exit
records, status FE → FC → F8, sequence numbers, a kind-2 firmware-info record, turn-off records at
boot from the PMIC reason), so the stock's Exit Info and HTML export read them after a return to
stock firmware. In addition it stores FW89's full crash report (~8.9 KiB: task, file:line,
registers, 128 stack words, last 2 KiB of log, NuttX dump; `fw89_logs.c`, `crashlog.h`) in
records the stock ignores.

## What the stock's code allows (summary of facts 15–20)

- **Record size**: the length byte limits a record to 4 + 255 bytes. The report cannot be one
  record; it is split.
- **Unknown kinds (7–255)** are classified 0 by the shared iterator and stepped over by L in the
  mount scan, the compactor and every reader; the mount scan only counts them; the compactor drops
  them (they still count toward its 10 KiB window). No path erases, aborts or stops logging because
  of them.
- **Kinds 4–6** are blob records: the scan moves the region limit to their blob address and the
  compactor copies blobs. Not usable for FW89's data without exactly mimicking the blob rules.
- **What does make the stock erase EXIT** (crash-time scan, config A080ABD8 byte +0xF = 2): a
  non-blank byte after the last record, fewer than 0xA1C bytes free, a header with status FF but
  other bytes written, a second kind-1 record, a record running past the limit. At boot the same
  conditions only request a compaction. FW89 must never leave any of these.
- **Compactor failure modes**: a step error or a second kind-1 aborts before the erase; the stock
  never erases on a parse failure in the compactor itself (only the crash-time scan does, above).

## Chosen encoding

- **Kind 0x89**, byte 0 = 0x01, status written FE → FC → F8 like every record, later F0 when
  copied to /data (any status in {FE, FC, F8, F0, E0, C0, 80, 00} is safe, fact 18).
- One report = a run of kind-0x89 records written **after** its kind-3 exit record:

```
+0  u8  0x01, u8 L (≤ 0xF8), u8 0x89, u8 status
+4  u16 seq of the kind-3 exit record it belongs to
+6  u8  part index, u8 part count
+8  u16 total report bytes, u16 reserved 0xFFFF
+12 u32 CRC-32 of the whole report (logring_crc32), same in every part
+16 up to 0xE8 bytes of the report
```

  L ≤ 0xF8 keeps every record the size of a stock exit record or less. 8.9 KiB → 40 records,
  ~9.9 KiB of EXIT per crash. A report is complete when all parts are F8 with matching seq and CRC.
- Rejected: one big record (impossible, u8 length); kinds 4–6 (blob semantics, limit moves, a
  9 KiB blob would take most of the stock compactor's 10 KiB buffer); data outside records (the
  stock's blank check would flag it and erase the block at its next crash).
- Stock booted after FW89: sees FW89's kind-3/kind-2/turn-off records as its own; skips kind 0x89;
  at its next compaction keeps the newest ~10 KiB and drops the 0x89 records (so it keeps fewer
  of its own records than usual). Nothing else changes. To be confirmed in the emulator (tests).

## Layout per phone

- EL71/E71/S68: the logical stream lives in the A halves (bytes 0–15 of every 32-byte segment);
  every program writes ≤ 16 bytes inside one A half, so every 1 KiB program region stays in control
  mode (nor-flash.md fact 16) and takes any number of further programs, including the later status
  byte changes. B halves are never written. Logical offset o → physical (o / 16) × 32 + o % 16.
- S75: contiguous; word/buffer programs anywhere (Intel/ST without regions).
- Order per record (power-cut safety, fact 3): status ← FE; bytes 0–2; status ← FC; body;
  status ← F8. A cut leaves FE (stepped over by 4 bytes) or FC (stepped over by L, not shown):
  both are harmless to the stock. Never program body bytes before the header (that would leave
  "FF status, other bytes written" = corrupt = erase at a stock crash).
- Order per crash: firmware-info record if FW89's strings changed → kind-3 exit record → kind-0x89
  parts. The stock-visible record first, so a cut mid-report still leaves the exit record.

## Split: siesexit library vs FW89

New repo `/workspace/siesexit`, submodule `third_party/siesexit` (url `../siesexit`), MIT like
sieffs and siegsm, a THIRD_PARTY.md row. Format facts move to `siesexit/doc/stock-exit.md`;
exit-crashlog.md keeps the facts with addresses and links there (like sieffs's doc/stock-ffs.md).

**siesexit** (no OS, no malloc, no locks, bounded stack; caller's buffers only):
- `siesexit_flash` like `sieffs_flash`: `read`, `program`, `erase` callbacks plus a layout flag
  (A-half / contiguous) and size; the library maps logical offsets itself.
- Parse/scan: the iterator as in facts 15–16, the mount-scan checks of fact 18 reported as flags
  (not acted on), free space, highest sequence, newest firmware info.
- Append: firmware info, exit record, power-off record, report parts, in the power-cut-safe order.
  **The append path must run in a panic**: no allocation, no locks, a fixed stack, only callbacks;
  the scan used before an append is the same bounded walk.
- Check: status changes F8 → F0 (and the stock's E0/C0 codes, fact 4).
- Compaction: same policy as the stock (keep newest ~0x2800 of kinds 2/3 + newest firmware info +
  block header), plus FW89 policy for 0x89: keep the newest report only if not yet copied (F8);
  erase + write back. Uses a caller-supplied buffer (~10 KiB + one report when kept).
- Format of an erased block (header 01 00 01 F8).
- Host: NOR simulator with both layouts and the EL71 region rules; a CLI `siesexit-dump
  <fullflash> <base> <layout>` printing records like Exit Info (cheap: exit2.py ported).

**FW89** (thin glue):
- Board map: EXIT base/size/layout per board (flashmap.json; "spare" region in architecture.md §4).
- Crash-time writer: the panic path fills the stock exit struct (type 7/2/3, code, ExitString,
  FILE, registers, CPSR, time) and the 0x89 report, then calls siesexit's append through a CFI
  glue built on today's `hal/src/cfi/cfi_crash.c` primitives (poll for a busy partition up to
  CRASHLOG_BUSY_US, suspend or wait out a /data program/erase in partition 7, program with IRQs
  off, read back). EXIT is in partition 7 with EEFULL and the /data tail, not a code partition, so
  no read-while-write problem for code; what must be handled: another program/erase in progress
  in the same partition (wait/suspend, then restore read-array mode), and EEFULL never touched.
  If less than one exit record + report + 0xFDC is free, write only the exit record (the report
  stays in `.sram_noinit` for the boot pass).
- Boot pass (IRQs on, from the platform log task): scan; for each kind-3/0x89 set at F8 copy to
  `/data/logs/crash-<n>.log` (n = sequence), then status → F0 (like ChkExit); fall back to the
  `.sram_noinit` copy when the flash write failed; append a turn-off record (type 1, PMIC turn-off
  reason as ExitCode/ExitString, "TurnOff!" etc., fact 7, pmic.md) once per boot; append FW89's
  firmware-info record when the strings changed; compact when free < 0xFDC + one full crash
  (~11 KiB), so a later stock crash never finds < 0xA1C free.
- Today's uncommitted crashlog-region writer (`cfi_crash.c`, `platform/logs/crashlog.c`,
  `crashrec.c`, `crashlog.h`, `test_crashrec.c`, `logs_test.py` changes): left untouched by this
  plan. Proposed fate, for the owner: keep `cfi_crash.c`'s flash primitives (busy wait, unlock,
  program, timings) as the siesexit glue; `crashrec.c`/`crashlog.h` (FWCL head + 1 KiB regions)
  are replaced by siesexit; `logs_test.py` changes adapt to the new copy names.

## Tests

- siesexit host: parse the owner's dumps read-only from outside the repo (never committed; path
  from an env var like FW89_EMU_FULLFLASH_<B>); append/check/compact round-trips on the simulator;
  power cut at every program step and every erase, re-scan must be clean and stock-safe (no flag
  of fact 18); region-rule checker for the EL71 layout; a "stock model" check implementing facts
  15–19 that asserts FW89 never leaves an erase-trigger condition.
- Emulator (`emu_test` lines in scripts/check.sh): FW89 panic → reboot → crash-<n>.log present,
  EXIT records valid on EL71 and S75; power-off record after a PMIC turn-off; compaction at boot.
  Stock-after-FW89: boot the stock fullflash with an EXIT block written by FW89 (records + 0x89
  parts + nearly full), force a stock compaction and a stock crash, check the stock keeps logging
  and doesn't erase (nortrace of erases on the EXIT block).

## Open questions for the owner

1. Kind number 0x89 acceptable? (any 7–255 is equally safe per facts 16–18.)
2. Keep a report in EXIT after it is copied to /data, or drop it at the next compaction?
3. FW89's firmware-info strings (build id, "OFFICIAL"/"DEVELOP", time, hw id, project).
4. Exit type for FW89 panics: 7 (Processor exit) for CPU exceptions, 2 (Exit) for asserts?
5. Fate of the uncommitted crashlog-region writer (above); does the "crashlog" flash region
   (D101) go away in favour of EXIT?
6. EELITE block 0x153 may override the boot scan thresholds; check the owner's EEPROMs?
