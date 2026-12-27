# EXIT: the stock firmware's crash and turn-off log

## Summary

The flash region the stock calls **EXIT** (EL71, E71, S68: A3FC0000–A3FFFFFF, 256 KiB; S75:
A3FE0000–A3FFFFFF, 128 KiB; SGOLD: one
128 KiB sector, fact 29) is a log-structured record store: the stock's exit (crash) history and
the reasons of past power-offs. FW89's flash map calls it "EXIT" too (architecture.md §4) and keeps
its crash reports there (decisions.md D101). The format with every rule a writer must keep is
written up in siesexit's [doc/stock-exit.md](../../third_party/siesexit/doc/stock-exit.md); this
file keeps the facts with their addresses.

- **At a crash** the stock's fatal-exit path fills a 0xF4-byte exit record in SRAM and, through a
  callback registered at start-up, appends it to EXIT **from inside the fatal handler**, polling
  the flash write to its end, before it restarts or halts.
- **At the next boot** it appends a record with the PMIC's turn-off reason of the last power-off,
  checks the last exit record and changes its status byte.
- Records are appended behind each other; a record's last header byte is a status byte whose
  bits are only cleared (FF → FE → FC → F8 → F0 → E0 → C0). Nothing is overwritten in place.
- When the block fills up the stock keeps about the newest 10 KiB, erases the block and writes
  them back. The SGOLD's erases it and starts again.
- The stock can show the log in its developer menu ("Exits" → "Exit Info") and export records as
  HTML files to `0:\Debug`. No AT/BFC reader was found.

The same format is in all seven fullflashes checked (EL71v45 ×2, E71v45, S68v31, S68v52, S75v40,
S75v47), and with small differences in 107 SGOLD ones (facts 29–33). FW89 writes its own records in it ("What FW89 does").

## Layout

All offsets are logical. **On the EL71 family (EL71, E71, S68) the logical stream lies in the
'A' halves only** (bytes 0–15 of every 32-byte segment; the 'B' halves stay 0xFF), the control-mode
rule of [nor-flash.md](nor-flash.md) fact 16. The S75's flash has no such rule: its stream is
contiguous. So the EL71's 256 KiB block holds 128 KiB of log, the same as the S75's.

```
block:  +0   4 bytes   block header, 01 00 01 F8 in every dump
        +4   records, back to back, up from the start
        ...  external data blobs of kind-4 records, down from the end
record: +0   u8   0x00 or 0x01 (exit records 0x00, info records 0x01)
        +1   u8   length L of the record after this 4-byte header
        +2   u8   kind: 2 firmware info, 3 exit record, 4 record with an external blob
        +3   u8   status (FF free; written FE, FC, F8; later F0, E0, C0)
        +4   L bytes
```

**Exit record** (kind 3, L = 0xF8, 0xFC bytes in all):

| Record offset | Exit-struct offset | Size | Field |
|---|---|---|---|
| +4 | – | u16 | sequence number, +1 per record, wraps to 1 (never 0) |
| +8 | +0x00 | u8 | always 0x04 in the dumps (format version; the viewer has "Exit Version unsupported") |
| +9 | +0x01 | u8 | exit type: 1 turn-off, 2 Exit, 3 Sexit, 4 Restart, 7 Processor exit |
| +0x0A | +0x02 | u16 | ExitCode (turn-off: the PMIC reason code; type 7: 0x205 data abort etc.) |
| +0x0C | +0x04 | u16 | "Checksum" (the viewer's name; 0 in exception records) |
| +0x10 | +0x08 | u32 | type 7: the faulting address (equals the PC below) |
| +0x14 | +0x0C | u32 | time, seconds since 1970-01-01 (0 when the clock wasn't set) |
| +0x18 | +0x10 | u32 | a running counter at the time of the exit (unit not determined) |
| +0x1C | +0x14 | char[32] | ExitString ("Address: 0xA019AA4C", "Overvoltage_VBATT", a task message) |
| +0x3C | +0x34 | char[32] | FILE: the headline ("Data_Abort!", "Undefined_Instruction", "Prefetch_Abort!", "TurnOff!", "TurnOff_PAsic!", "TurnOff_Exit!") or the exiting task/module ("ffs_main", "ddspa", "mopi_mem_s") |
| +0x5C | +0x54 | 64 bytes | caller-supplied context (stack words, text); format depends on the exit |
| +0x9C | +0x94 | 16 × u32 | r0–r15 (r15 = PC) |
| +0xDC | +0xD4 | u32 | CPSR |
| +0xE0 | +0xD8 | u32 | 0 in all dumps |
| +0xE4 | +0xDC | 20 bytes | an optional registered context block (copied if registered) |
| +0xF8 | +0xF0 | u16 | CepId (the running process id) |
| +0xFA | +0xF2 | u8 | written with the time (0x7F, 0x08, 0x10 seen; likely the time-zone byte) |
| +0xFB | +0xF3 | u8 | length/flag of the +0xDC block |

**Firmware-info record** (kind 2, L = 0x73 on the EL71 family, 0x75 on the S68/S75): a 5-byte
offset table at +4 and from +0xC five NUL-terminated strings: the build id with model and version
(`"45 M_x75plat_MP_main_1.0 m75i18#main_1.0_V132.2"`, S75: `"…_V79.24.1"`), `"OFFICIAL"`,
the build time (`"20061124T142710+0100"`), the hardware id (`"mch_x75idbi18"`) and the project
(`"M_swiftemea_TH"` EL71, `"M_polaremea_TH"` S68, `"M_minosemea_TH"` S75). Written only when the
strings differ from the last such record, so a firmware update adds one (S75v47: four, v32 → v47).

**Kind-4 record** (L = 0x30): a named data blob (for example "Exit_CepName", the name of the
crashed process) stored from the block's end downwards; the record holds its location and size.

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | The region is a flash partition opened by name: "EXIT" (volume 0) and "EXIT_EXT" (volume 1); the partition size is read from the open. Erase, program and read go through three wrappers on that handle. The stock's flash region table also lists A3FC0000 with size 0x40000. | el71 | Ghidra /es89/EL71 A0570550 (open, names at A0820C24 and inline), A0570610 (program), A05706A0 (erase), A0570660 (read); handle at A8F59414; table entry at A0823A78 | from stock code |
| 2 | Block and record layout as in "Layout": 4-byte block header, records at +4 with a 4-byte header (flag, length, kind, status), an allocator that grows records upwards from offset 4 and blobs downwards from the end. | all | A055E0A8 (allocator, kinds 0/1/2), A055E770 (mount scan accepts status FE/FC/F8/F0/E0/C0/80/00); bytes of the dumps below | from stock code; verified (dumps) |
| 3 | **Writing a record**: status byte ← FE, header bytes 0–2, status ← FC, body from +4 (L bytes), for kind 4 the blob, status ← F8. A record whose status is FE or FC was interrupted. Status constants at A08209BE–A08209C0 (FE, FC, F8). | el71 | A0560660 (start, polls A056023C until done), A056023C (state machine) | from stock code |
| 4 | **Later status changes** (one program of the status byte): F0, E0 or C0 for request codes 4, 6, 8. The boot-time check ("ChkExit") makes them; all but the newest record in every dump are F0 or E0. The EL71v45 dump's newest record (seq 1173, type 2, "ffs_main", 2026-11-23) is still F8: written, not yet checked. What separates F0 from E0 isn't determined. | el71 | A04E5220 (codes → F0/E0/C0), A0560744 (programs the byte), A04E62E4 ("ChkArea", "ChkExit", "ChkTurnOff" messages) | from stock code; verified (dumps) |
| 5 | **Exit record written at crash time.** The fatal-exit handler (A0560A34) picks SRAM 0x81E68 for the exit struct (0x81F5C for a recursive exit), fills type, code, strings and registers, then calls a callback registered at start-up (A04E4940 registers A04E43FC; stored XORed with 0xAAAAAAAA). A04E43FC prints the record on the debug UART (">>EXIT<<", ExitType, ExitCode, FILE, address, ExitString, CepId, CepName, CPSR, Checksum), appends a firmware-info record if the strings changed, then the 0xFC-byte exit record and the kind-4 blobs, each written to the end synchronously. Only after that does the handler restart or halt (watchdog.md facts 25, 27). | el71 | A0560A34–A0560CD0 (call at A0560CD0), A04E43FC, print_exit | from stock code |
| 6 | The interrupt state during the write isn't determined. The writes are polled to completion in the handler's own loop, so they don't need the flash task. | el71 | A0560660 | open |
| 7 | **Turn-off record written at the next boot**: during start-up the stock reads the PMIC's turn-off reason and appends an exit record with type 1, the PMIC code as ExitCode, the reason text from the PMIC table (e.g. "No_Reason_Stored", "Overvoltage_VBATT", "Undervoltage_REG_1") as ExitString and "TurnOff!", "TurnOff_PAsic!" or "TurnOff_Exit!" as FILE. Type 1 makes up most records (EL71v45: 288 of 289). | all | A04E6084, A04E5FE0, PMIC_GetTurnoffReason (A04FD594); [pmic.md](pmic.md) | from stock code; verified (dumps) |
| 8 | Records aren't written before the store's mount scan has finished (store state < 6 → refused) or while the store is busy. | el71 | A04E5FE0, A0560660 (A04E3BE4 state) | from stock code |
| 9 | **Compaction, not rotation**: when space runs out the stock collects the block header, the newest firmware-info record and the newest records that fit about 10 KiB (0x2800) plus their blobs into a 0x281C-byte RAM buffer, erases the block and writes the buffer back, then posts message 0x40F0. Below 10 KiB in use it does nothing. | el71 | A055E2A8 (collect), A055E770 states 4–8 (malloc 0x281C, erase, two programs) | from stock code |
| 10 | Capacity: 128 KiB of log per phone, about 520 exit records of 0xFC bytes. Seen: EL71v45 291 records (seq 885–1173, 0x11D2B bytes used), E71v45 249, S68v52 123, owner's S68v31 18, S75v40 115, S75v47 301 (seq 676–972), MyEL71 29. | all | fullflash dumps, offset = address − 0xA0000000 | verified (dumps) |
| 11 | Exception records (type 7) carry the faulting address in +0x10, in ExitString and in r15; e.g. S75v47 seq 676 "Data_Abort!" at A019AA4C, CPSR 0x80000030. Task exits (type 2) carry the task's name in FILE and its message in ExitString. | s75, el71 | dumps | verified (dumps) |
| 12 | **Readers in the stock**: a developer-menu entry "Exits" → "->Exit Info" (menu table A08204F0, handler A055C2E8) lists records ("Exit-No: %d  !! NEW !!", "Exit-Date", "Project Info of Exit", "Sexit Blacklist", "Exit Help"); an export writes records as `0:\Debug\ExitSave-%02d.html` ("Unreadable_Exit!-??.html" for damaged ones, A05028EE via the table at A08109C0, folder from A0502806 index 3). Whether a retail phone reaches that menu isn't known. | el71 | strings A055B4F8–A055C654, A0502D60–A0502DFC; A04E3008 | from stock code |
| 13 | No AT command, BFC service or OBEX path reading EXIT was found. Outside the phone the only way is a fullflash read (the bytes at the offsets above). | el71 | string and xref search | not found (negative search) |
| 14 | The S68 (v31, v52), E71v45 and S75 (v40, v47) dumps have the same block header, record header and exit-record layout; on the EL71 family the stream is in A halves, on the S75 contiguous. The S68/S75 firmware addresses of the writer weren't looked up. | s68, s75, e71 | dumps | verified (dumps) |
| 15 | **The record iterator** (shared by the mount scan, the compactor and the readers) walks forward from offset 0; the block header is itself a record (kind 1, L 0). Per header: status FF with the other three bytes FF is the end (5); status FF with any other byte not FF is corrupt (8); status FE (only the status programmed) steps 4 bytes without using L; any other status steps 4 + L. A step reaching the region's limit returns 7. The **length field is one byte**: a record is at most 4 + 255 bytes. | el71 | A055F754 (classify), A055F6C8 (step), A055F640 (init), A055F668 (body read, bound-checked against the limit) | from stock code |
| 16 | **Classification by kind**: 1 block header, 2 firmware info, 3 exit record, **4, 5 and 6 all "record with a blob"**; each only when the status lies in a per-mode window (tables A0820992/A082099D for kinds 3–6, A08209A8/A08209B3 for 1–2; mode 3: kinds 1–2 E0…F8, **kind 3 F8 only**, kinds 4–6 use mode 0's window C0…FC). Records with status FE or FD are skipped inside the classifier. **Any other kind (0, 7–255), or a status outside the window, classifies as 0 and is stepped over by L**: no error. | el71 | A055F754, tables A0820990–A08209BF | from stock code |
| 17 | **Compactor** (A055E2A8): skips the oldest records, summing 4 + L (and the blob size at record +0xC for kinds 4–6) until the rest is under 0x2800 bytes, remembering the newest kind-2 record; a second kind-1 record aborts (3, nothing erased). It then skips leading kind-4–6 records, copies the block header, the newest firmware info, and every later kind-2 and kind-3 record into a RAM buffer, and for kinds 4–6 the blob too (blob address at record +4, size u32 at +0xC; blobs packed down from buffer +0x2800, the record's address rewritten). **Kind-0 and unknown-kind records count toward the 10 KiB but are not copied** (dropped). A step error (7, 8, 9) aborts with 3 before anything is erased. The buffer is malloc(0x281C) (0x1C bytes bookkeeping); erase and the two programs follow (fact 9). | el71 | A055E2A8; A055E770 states 4–8 | from stock code |
| 18 | **Mount scan** (A055E770, run before every append): kind 0 or status outside E0…F8 count as "other", an unknown kind with status E0…F8 counts as "unknown" (counter A8E2E028): neither is an error. A status byte not in {FE, FC, F8, F0, E0, C0, 80, 00} counts as bad; a second kind-1, a kind 3 without a kind 2 before it, a kind 4–6 without a kind 3 before it, a sequence not above the last, or a blob read failing are each handled by a byte of the scan's configuration. Kinds 4–6 set the region's limit to their blob address (A8F593C4). After the walk the scan checks that the next N bytes are blank (A055FED4, 128-byte reads); too few left (7) or a non-blank byte (6) sets an error flag. | el71 | A055E770 state 3, A055FED4, A055E044 (free = limit − write pointer) | from stock code |
| 19 | **Scan configurations**: at a crash the writer (A04E43FC → A055F1AC) uses the ROM block A080ABD8: N = 0x1FC + 0x820 = 0xA1C, and byte +0xF = 2, +9 = 2, +0xC = 2. With 2, a flagged error (free area not blank, **less than 0xA1C bytes free**, a corrupt header, a second kind-1 record) **erases the whole EXIT block** (A04E3D74 "Reg-Erase", via A055F384). The boot path (A04E5678, set 1 from A055E150: EELITE block 0x153 if it is 80 bytes with version 1, else ROM A0820934) uses N = 0x5DC + 0xA00 = 0xFDC and byte +0xF = 1: a flagged error only requests the compaction (A8E2DFFC = 1). Bad status bytes (+0xD) and unknown kinds are only counted in both. | el71 | A080ABD8, A0820934–A0820983, A04E43FC (call at A04E4480), A04E5678, A055E150, A04E3D74 | from stock code; EELITE 0x153: fact 21 |
| 20 | **Readers** (next-exit lookup A055FC6C, used by the viewer and export; also A055F990, A055F928, A055F250, A04E558C) go through the same iterator: they act on kind 3 (byte 0 < 2, L ≠ 0), the kind-4 record right after it and kind 1; anything else classifies as 0 and is stepped over. | el71 | A055FC6C, callers of A055F754 | from stock code; the menu's drawing code not followed |
| 21 | **EELITE block 0x153 is absent** in every dump checked (EL71v45, E71v45, S75v40, S75v47, S68v31, S68v52): the boot scan uses the ROM defaults at A0820934. The S66's EELITE has a different layout and wasn't counted. | el71, e71, s75, s68 | EELITE block lists of the dumps (siesexit's dump test) | verified (dumps) |
| 22 | **Compactor amounts**: used = size − free; with used ≤ 0x2800 it does nothing (returns 1). The skip loop sums 4 + L of each record (the newest firmware info is replaced, not summed; a blob's size is added) while the sum is below used − 0x2800. A step error in the skip phase aborts with 3; in the copy phase it only ends the copy. Because the copy uses the mode-3 window (fact 16), **only unchecked (F8) exit records survive a compaction**: checked ones (F0/E0) are dropped. | el71 | A055E2A8, tables A0820990–A08209BF | from stock code; matches siesexit's compaction oracle on the dumps |
| 23 | **Kinds 4–6**: body +0 is the blob's flash address, +8 its size (u32); the lowest blob address is the region's limit for records. E71v45 holds 74 such records, EL71v45 one. | el71, e71 | A055E770, dumps | verified (dumps) |
| 24 | **Type-7 codes and texts**: 0x203 undefined instruction (FILE "Undefined_Instruction!"), 0x205 data abort ("Data_Abort!"), 0x206 prefetch abort ("Prefetch_Abort!"); ExitString "Address: 0x%08X". **Turn-off texts** by PMIC reason 1–9: No_Reason_Stored, Undervoltage_VBATT, Undervoltage_REG_3, Undervoltage_REG_2a, Undervoltage_REG_1, Shutdown_By_Register, WatchDog_min_Time, WatchDog_max_Time, Overvoltage_VBATT; FILE "TurnOff!" or "TurnOff_PAsic!". | all | strings and dumps | verified (dumps) |
| 25 | **The stock accepts FW89's EXIT** (emulator, EL71v45 on a copy with the EXIT of an FW89 run: header, FW89 firmware info, turn-off records, unchecked type-7 exits with kind-0x89 report parts): it boots to the idle screen, lists the records, leaves the unchecked ones (F8) as they are within 90 s and appends its own firmware info; FW89's kind-0x89 parts are left as they are and nothing is erased. | el71 | emulator, siesexit-dump before and after | verified (emulator) |
| 26 | **The crash callbacks.** The fatal-exit handler A0560A34 runs up to 8 callbacks registered with A0560984 (function, priority), in the order of their priorities 1 to 5, before it fills the rest of its record and stops. Known: 2 the TPU (fact 27), 3 the SIM (fact 28), 4 the charge gate and 5 the click sound ([pmic.md](pmic.md) fact 38). | el71 | A0560A34, A0560984; registrations A0984780, SIMDD_Init A05795B0, A04FA58C, A04FA598 | from stock code |
| 27 | **The transmitter in a crash** (A098471A, priority 2): TPU_TGER = the word at 0x3184 without the extra groups of 0x3188 ([gsm-l1.md](gsm-l1.md) fact 31), then TPU_PARAM = 1 (TINI, with FDIS clear, so the fade-out unit is on; it runs at 3), then TPU_FADE = 0. The counter keeps running. | el71 | A098471A–A0984730; literals A09849FC (0x3184), A0984A00 (F6400040) | from stock code; that the fade-out unit ends a transmission: inference from its name |
| 28 | **The SIM in a crash** (A0579548, priority 3): the SIM module's clock on (SIM_CLC bit 0 clear), then SIM_CON bit by bit: UARTON off, SIMRST low, CLKHIGH clear, SIMON off (the card's clock), SIMIOL off (the I/O line). SIMEN stays, and the supply isn't switched: that needs the PMIC's I2C. | el71 | A0579548–A05795AC, A08071AC, A0807170 | from stock code |
| 29 | **EXIT on the SGOLD** is one 128 KiB sector, the only one of its table entry, with a contiguous stream: 200000–220000 on layout A, 1FA0000–1FC0000 on layouts B, in every one of 107 distinct dumps. In both it shares its 2 MiB partition with EEFULL and stock volumes. 100 dumps have the header 01 00 01 F8; 7 factory-new ones (C65v12, S65v12, SK65v34, SL65v12 and v49, a clean ME75v22) have 00 00 01 F8. | s66, s65, sp65, cx65, cx70, m65, c65, c6v, c72, sl65, c75, me75, cf75, cx75, m75, sk65 | dumps; `tools/re/stock_volumes.py --check` | verified (dumps) |
| 30 | **SGOLD records.** Only kinds 1, 2 (firmware info, L 60–7C) and 3 (exit, L F8) occur. An exit record's version byte is **3** in all of 15,125 (SGOLD2: 4), its type 1 (10,158), 2 (4,902), 8 (57) or 3 (8), **never 7**: an abort is type 2 with ExitCode 0x203, 0x205 or 0x206, FILE "Data_Abort!" and the like, ExitString "Address: 0x%08X" and the address at body +0C. A turn-off has 1 at body +0A and the texts of fact 24. | as 29 | dumps | verified (dumps) |
| 31 | **The SGOLD's walker, statuses, order of writing and classes are the EL71's** (facts 3, 15, 16), and unknown kinds are only counted. **It never compacts.** Before a crash record it scans with the settings at A0B88590: 0x1FC bytes free and blank, else, or with a corrupt header, a second kind-1 record or one past the limit, **"Reg-Erase" of the whole region**; the sequence goes on (dumps restart at 519, 1038, 6229 …). At boot (EELITE block 0x153, else ROM A147C5D8) it wants 0x100 bytes, erases nothing for want of them, and then writes no turn-off record. A first record that isn't a kind-1 header, or one with a flag above 1, is erased at any scan. FW89's reserve of 0xFDC bytes (fact 19) is above both. | s66 | S66v34: scan step A142727C, start A1427A48, header A12F957C, next record A12F94F0, blank check A12F9A14, find A12F98D0, settings A1427078, space A1426FE0, known kinds A142719C, write step A0C5AC90, header write A0C5AF28, status A0C5B14C, exit record A14096A8, turn-off A12549E0, erase A137A6F0 | from stock code |
| 32 | **A block header's flag** 1 stands for the whole region, 0 for its first 0x200 bytes, and any other is damage. The EL71 has the same rule in its mount scan. | s66, el71 | S66v34 A142727C; EL71v45 A055E770 | from stock code |
| 33 | **The code of fact 31 is the same** in C65 v12, v54, v56; C6V v25; C72 v16, v22; C75 v22, v24, v47; CF75 v07, v10, v22, v23; CX65 v50; CX70 v25, v50, v56; CX75 v05, v12, v13, v25; M65 v58; M75 v12, v25; ME75 v22; S65 v12, v16, v25, v50, v58; S66 v54; SK65 v34, v50; SL65 v12, v43, v50, v53; SP65 v50, but for the order of some instructions and, on the 75 series, four structure offsets; the settings are equal. The prototype S66 v00 is compiled differently and has the same logic and crash settings (A1102E1C). | as 29 | functions compared with addresses masked | from stock code |
| 34 | **The SGOLD's stock accepts an EXIT written by FW89** (kept stock records, FW89's exits, kind-0x89 parts, a compacted log): it starts, erases nothing, sets the newest exit record from F8 to F0 and appends its own kind-2 record. | s66, s65, c75, sk65 | S66v34, S65v58, C75v24, SK65v50 started on the flash `logs_test.py` leaves | verified (emulator) |

## What FW89 does

FW89 writes its crash reports, and turn-off records for faults only ([logs.md](../logs.md)), here in the stock's format (decisions.md D101,
library siesexit). The report goes into records of kind 0x89 behind its exit record; their layout,
the write order and the free-space rules are in siesexit's
[doc/stock-exit.md](../../third_party/siesexit/doc/stock-exit.md). The stock-visible exit record is
written first, so a cut in the middle of a report still leaves it. A report is several payloads of that
kind, numbered from 0, each whole with its own CRC-32, so what was written before a fault or the end
of the power is readable; number 0xFFFE is the line that says what was cut. A hang's exit record is
type 2 with the thread's name as FILE and the watchdog's reason as ExitString.

On the SGOLD everything goes into the stock's EXIT too, with that stock's record version and types
(`exitlog_as_stock()`, `exit_version` in the board table). The storage arms the sector
(`fw89_sgold_storage.c`, `crashlog_arm()`) once the phone's map is known, if the flash is writable and
the stock's table has EXIT where boardgen's `SGOLD_EXIT` does. Neither the drives nor the apps area
have it.

### Consequences for FW89's own records

- One record carries at most 255 bytes, so FW89's ~8.9 KiB report is split into records (about 40,
  ~9.9 KiB of EXIT per crash).
- A kind the stock doesn't know (7–255) is skipped by every stock walk, never makes the scan erase
  or stop, and is dropped at the stock's next compaction (it still counts toward the 10 KiB kept,
  so fewer stock records survive). FW89's own compaction keeps more, unread crashes first and the checked
  ones too, each with its report, and leaves out a kind 4–6 record cut before its blob's size was written,
  which the stock would copy unchecked. Kinds 4–6 carry blob semantics (limit, blob copy): not usable.
- Never write a second kind-1 record, never a status byte outside {FE, FC, F8, F0, E0, C0, 80, 00},
  never leave non-0xFF bytes after the last record, and leave at least 0xFDC bytes free: a stock
  firmware that crashes with less than 0xA1C free erases the block (fact 19).
- A start of the stock leaves a damaged block as it is, and its next crash erases it. FW89's start
  rewrites it from the records in front of the damage
  ([logs.md](../logs.md#where-a-panic-writes)).
- Never program body bytes before the header: status FF with other bytes written is corrupt, and a
  stock crash then erases the block (facts 15, 19).

## Open questions

- Meaning of F0 vs E0 vs C0 beyond "checked".
- Units of the +0x18 counter; meaning of +0x0C, +0xE0, +0xFA.
- The CPU state (IRQ/FIQ masked?) while the fatal handler writes.
- Whether "EXIT_EXT" exists on any phone.
- What the viewer's drawing code does with an exit record of unusual content (only the iterator
  and the next-exit lookup were followed).
