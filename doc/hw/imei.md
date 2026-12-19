# The IMEI in the flash's OTP

## Summary

The phone's IMEI is programmed once into the one-time-programmable (OTP) area of the flash die on
CS0, the die the bootcore is on: **14 digits in 7 BCD bytes, low nibble first, without the check
digit** (the 15th digit is the Luhn digit of the 14). It is not encrypted. Where it lies depends
on the command set:

- **Intel/ST dies** (EL71 and S68: ST M58PR512LE 0020:8819; S75: Intel 0089:880D): the second
  protection register, PR1. Its lock word is at word 0x89 of the identifier space and its data
  starts at word 0x8A. The stock reads it in **CFI Query mode** (0x98), a byte at a time, then
  writes Read Array (0xFF).
- **AMD dies** (the owner's S75: Spansion S29WS256N 0001:227E:2230): the customer part of the
  **Secured Silicon sector**, at byte offset 0x100 of the sector (the factory part, 0x000–0x0FF,
  holds the ESN). The stock enters it with 0xAA, 0x55, **0x88** (unlock cycles at word 0x555 and
  0x2AA of the die's first sector, 0x88 at word 0x555), reads, and leaves it with **0xAA, 0x55,
  0x90, then 0x00**.

The stock checks only that every nibble of the 7 bytes is a decimal digit; all 0xFF is "blank"
(never programmed). Its own IMEI comes from the EEPROM (EELITE block 76, EEFULL block 5009); the
OTP copy is compared with it, and programmed from it when the OTP is blank and unlocked.

FW89 reads the 8 bytes of the IMEI area once at boot, before anything else reads the flash and
before the MMU and caches are on, from SRAM with IRQ and FIQ masked (fact 13). Nothing is ever
written to the OTP or a protection register.

When the OTP gives no IMEI (blank, not read, not BCD, a wrong check digit), FW89 takes the
stock's own copy from the EEPROM (the owner, 2026-12-18): **EELITE 76, else EEFULL 5009**, both
10 bytes, encrypted with an 8-round cipher whose two 16-entry nibble tables and 8 one-byte keys
are in every stock (facts 15–21). The tables and keys are stock data: the build finds them in the
board's fullflash by pattern (`tools/imei_cipher.py`, as D124 bundles stock data) and checks them
by decrypting that fullflash's own 76 and 5009 into valid IMEIs; nothing of them is committed.

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | **The OTP's areas** (a table of 4 sizes in bytes, 8, 0x18, 0x20, 0x40): area 0 at OTP byte 0, area 1 at 8, area 2 at 0x20, area 3 at 0x40 (each area's offset is the sum of the sizes before it). A read gives the area, an offset in it and a length; more than the area's size is refused (error 0x1C), an area past 3 too (0x1B). | el71 | Ghidra `/es89/EL71` `FUN_a04f4ed0` (A04F4ED0), the size table at A08BA154 | from stock code |
| 2 | **The IMEI is area 0, bytes 0–6:** the IMEI service reads 7 bytes of area 0 at offset 0 into its state (`FUN_a0585a80`, the call at A0585D38, after the lock-state reply 0x262B), only when the lock state says "locked" (fact 6). It programs the same 7 bytes from its own copy when the OTP is blank (`FUN_a0586148`, the call of `FUN_a04f4dc4` at A05861C0: 7 bytes of area 0; then `FUN_a04f50ec`, the lock, from the reply 0x262D). | el71 | Ghidra `/es89/EL71` `FUN_a0585a80`, `FUN_a0586148` | from stock code |
| 3 | **The check** of the 7 OTP bytes (`FUN_a05854fc`, A05854FC): leading 0xFF bytes are blank; any nibble above 9 makes the OTP "invalid" (the stock logs the 7 bytes in hex and stops with error 0x214, or shows it in service mode); otherwise "valid". With the OTP unlocked the state is "blank" whatever the bytes. There is no check digit in the OTP and none is checked. | el71 | Ghidra `/es89/EL71` `FUN_a05854fc` | from stock code |
| 4 | **The digit order:** the stock's BCD-to-text routine (`FUN_a062c3b8`, A062C3B8) takes the low nibble of each byte first, then the high one ("0123456789*#+"). The emulator stores the IMEI the same way: digit 2k in the low nibble of byte k, digits 0–13, then 0xFF as byte 7 (`src/siemens/otp.cpp`, `imeiToOtp`). | el71; emulator | Ghidra `/es89/EL71` `FUN_a062c3b8`; pmb887x-emu `src/siemens/otp.cpp` lines 10–22 | from stock code; emulator model |
| 5 | **Where the OTP lies, per chip:** the flash driver keeps a descriptor per chip type (0x114 bytes; word 5 the OTP's size in bytes, word 6 its offset, word 7 the base offset of the partition or sector it is read through; words 2–4 the same for the ESN). Its Intel/ST types and both AMD types: | el71, s75, s68 | Ghidra `/es89/EL71` `FUN_a12f93a8` (A12F93A8, the copy), the type list at A8FAEA98 (SRAM copy) | from stock code |
| 5a | type 7 and 0xC (0089:880D, 0020:880D, 32 MiB): ESN 8 bytes at word 0x80, OTP 0x100 bytes at **word 0x89** (lock word; data from word 0x8A), read through the partition at **+0x1E00000** (partition 15) | s75 (Intel) | descriptor at A12F9A14 in EL71v45, 0x13BAF50 in S75v40, 0x13BE394 in S75v47, 0x1093860 in S68v52 | from stock code |
| 5b | type 0xB and 0xE (0089:887E, **0020:8819**, 64 MiB): ESN 8 bytes at word 0x80, OTP 0x100 bytes at **word 0x89**, through partition 0 (base +0) | el71, s68 | descriptor at A12F9E64 in EL71v45, 0x13BB3A0 in S75v40, 0x1093CB0 in S68v52 | from stock code |
| 5c | type 0x12 (**0001:227E:2230**, the S29WS256N, 32 MiB): ESN 0x80 bytes at Secured Silicon byte 0, OTP 0x100 bytes at **Secured Silicon byte 0x100**, through the die's first sector (base +0) | s75 (owner's) | descriptor at A12F97EC in EL71v45, 0x13BAD28 in S75v40, 0x13BE16C in S75v47, 0x1093638 in S68v52 | from stock code |
| 5d | type 0x14 (another 0001:227E part, 32 MiB): ESN 0x20 bytes, OTP 0x100 bytes at byte 0x1F00 of the sector at +0x1FFE000 | – | descriptor at A12F9F78 in EL71v45 | from stock code |
| 6 | **The chip table** that gives the type: index, vendor, device; 0x12 = 0001:227E:2230, 0x10 = 0001:227E:2218, 0x13 = 0001:227E:2223, 7 = 0089:880D, 0xE = 0020:8819 ([nor-flash.md](nor-flash.md) facts 24–25). | s75 | S75v40 at A13A4364 (16 entries of 3 words) | from stock code |
| 7 | **Intel/ST read** (`FUN_a12f4450`, A12F4450, the job "OTP Qry"): the address is the chip's base + the descriptor's base offset + the OTP offset (word 0x89) × 2. The lock word is read at that address in CFI Query mode; the area's bytes are read **one at a time: 0x98 written at the address of the first data word (word 0x8A), the byte read at that address + the byte's offset, 0xFF written there** (`FUN_a12f42d0`, A12F42D0). Each read runs with IRQ disabled (`FUN_a12f581c`). The lock is "locked" when bit 1 of the lock word is 0. | el71, s68, s75 (Intel) | Ghidra `/es89/EL71` `FUN_a12f4450`, `FUN_a12f4298`, `FUN_a12f42d0`, `FUN_a12f581c` | from stock code |
| 8 | **AMD read** (`FUN_a12f2dac`, A12F2DAC): the lock state from the lock register (bit 6; `FUN_a12f27f8`); each byte: **0xAA at the sector + 0xAAA, 0x55 at + 0x554, 0x88 at + 0xAAA** (Secured Silicon entry, `FUN_a12f2aec`), the byte read at the sector + OTP offset (0x100) + the byte's offset, then **0xAA, 0x55, 0x90 at + 0xAAA and 0x00 at the sector** (exit, `FUN_a12f2abc`), with IRQ disabled. The unlock address is the sector address masked with 0xFFFFC000 (0xFFFFF000 for type 0x10; `FUN_a12f4180`). | s75 (owner's) | Ghidra `/es89/EL71` `FUN_a12f2dac`, `FUN_a12f2b14`, `FUN_a12f2aec`, `FUN_a12f2abc`, `FUN_a12f2460`, `FUN_a12f4180` | from stock code |
| 9 | **What the stock does in the emulator** (60 s from power-on, the emulator's test identity): EL71v45 and S68v52 read the ESN (OTP0, words 0x81–0x84 in Read Identifier mode, each word twice, then 0xFF) and the PR1 lock word **in partition 0 with 0x98**, which reads 0xFFFF (unlocked), so they don't read the IMEI bytes. S75v40 on the Intel parts reads the PR1 lock word through **partition 15**. S75v40 on the S29WS256N reads the lock register, then enters and leaves the Secured Silicon sector of die 0 (bank 0) once per byte. | el71, s75, s68 | `pmb887x-emu --fullflash COPY --headless --siemens-recalc --trace FLASH0` (S75 Spansion: a board file extending siemens-s75 with `flash = { vid = 0x0001, pid = [0x227E, 0x2230, 0x2200] }` on FLASH0 and FLASH1) | verified (emulator trace) |
| 10 | **The emulator's OTP:** `--siemens-imei N` becomes OTP1, the 7 BCD bytes then 0xFF; `--siemens-esn` becomes OTP0 (the ESN's four bytes XORed with 32 E5 F7 03, last byte first, then four zero bytes). Intel/ST: OTP1 is PR1 (lock word 0x89, kept 0xFFFF, data from word 0x8A), readable in CFI Query and Read Identifier mode in every partition. AMD: OTP0 is the Secured Silicon sector's words 0–127, OTP1 words 128–255 (the S29WS256N's PRI says 2^7 words per part). Without these options, for a flash the emulator can't identify (any FW89 flash: the model records at 0x8FC70 lie in the firmware slot), the OTP holds its defaults, **ESN 12345678 and IMEI 490154203237518**; the `.esn` sidecar matters only when a tool passes its values with `--siemens-esn`/`--siemens-imei` (`tools/emu/emu.py` does when it finds one). | emulator | pmb887x-emu `src/main.cpp` lines 448–500, `src/siemens/otp.cpp`, `qemu/hw/block/cfi-flash/intel.c` (`cfi_intel_query_read`), `amd.c` (`cfi_amd_secsi_find`, lines 1193–1205), `parts.c`; [../research/emulator-audit.md](../research/emulator-audit.md#esn) | emulator model (read, not copied) |
| 11 | **The Intel/ST PRI** of both Intel/ST parts declares two protection fields: PR0 lock at 0x80 with 2^3 factory and 2^3 user bytes, PR1 lock at 0x89 with 16 groups of 2^4 bytes; the PRI itself starts at word 0x10A, so words 0x80–0x109 are the protection registers in CFI Query mode. | el71, s68, s75 (Intel) | pmb887x-emu `parts.c` (`flash_0020_8819_pri`, `flash_0089_880d_pri`, from the parts' CFI dumps) | emulator model |
| 12 | **The Secured Silicon sector overlays the die's first sector** while it is entered: reads of bank 0 return the OTP, not the bootcore. Reset (0xF0) does not leave it; only the exit sequence (fact 8) does. | s75 (owner's) | Spansion S29WS256N datasheet (Secured Silicon Sector, command definitions); pmb887x-emu `amd.c` lines 1096–1100 | datasheet; emulator model |
| 13 | **FW89's read** (`hal_boot_flash_otp`, `hal/src/boot/flash_otp.S`; D38 amended 2026-12-11, the IMEI): once at boot, from `hal_boot_ebu()` (flash image, through the slow alias CS4 while CS0 is off) or `hal_boot_ebu_ram()` (RAM boot, right after CS0's ID probe), from SRAM with IRQ and FIQ masked, the MMU and caches off and the alias's write protection lifted only around it: after `hal_boot_flash_id` gave the command set, Intel/ST 0x98 at word 0x555, words 0x8A–0x8D, 0xFF (the stock's mode and words, read through partition 0 as on the EL71); AMD 0xAA, 0x55, 0x88, words 0x80–0x83 (byte 0x100), 0xAA, 0x55, 0x90, 0x00 (the stock's sequence, the four words in one entry). It doesn't read the lock state. | el71, s75, s68 | this repository | verified (emulator) |
| 15 | **The EEPROM copies**: EELITE block **76** and EEFULL block **5009**, each 10 bytes, version 0, on EL71v45, E71v45, S75v40lg1, S68v52 and S66v34 (the S66's layout A: EELITE 0xFE0000, 128 KiB; EEFULL 0x220000, 256 KiB). Both decrypt (fact 16) to the same valid IMEI on every one of the five; on S75v40lg1 and S68v52 it is the emulator's default 490154203237518 (the dumps carry a test identity). | el71, e71, s75, s68, s66 | `tools/eeprom.py`, `tools/imei_cipher.py` on the fullflashes | verified (fullflash) |
| 16 | **The decrypt** (EL71 `FUN_a0d5d300`, A0D5D300, read only): its arguments are the EEFULL copy (A), the EELITE copy (B) and the output. It runs **8 rounds alternating A and B**: A takes keys 0, 2, 4, 6 and B keys 1, 3, 5, 7, each round `FUN_a0d5d244` with the key as an immediate (`mov r1,#imm` before each of the 8 calls, A0D5D340 onwards). Then it compares A's first 8 bytes with B's (if they differ it tries B inverted, and fails with 1 when they still differ; the inverted case returns 4 and sets a flag at A8EFB0F0), checks the checksums (fact 18; 2 or 3 on failure) and copies A out. FW89 decrypts each copy alone (fact 19). | el71 | Ghidra /EL71 | verified (Ghidra, fullflash) |
| 17 | **A round** (`FUN_a0d5d244`, A0D5D244) on 10 bytes x with key k: for i = 0..4, t = (HI[x[5+i] >> 4] << 4 & 0xF0) \| LO[x[5+i] & 15]; f = t, complemented for odd i, XOR k (`FUN_a0db5bfc`, A0DB5BFC); the new x is (x[5..9], x[0..4] XOR f). HI comes from the literal at A0D5D494 (= A0FF4B0C, loaded into lr), LO from A0D5D490 (= A0FF4B1C, into r3): two adjacent 16-byte tables. | el71 | Ghidra /EL71 | verified (Ghidra, fullflash) |
| 18 | **The plain text**: bytes 0–6 the IMEI's 14 digits in BCD, low nibble first (as the OTP, fact 4); byte 7 the Luhn digit << 4; byte 8 a checksum, the XOR of the odd bytes 1, 3, 5, 7 in the EEFULL copy and of the even bytes 0, 2, 4, 6 in the EELITE copy; byte 9 the complement of the XOR of bytes 0–7. | el71, e71, s75, s68, s66 | Ghidra /EL71 (A0D5D300's checks), the five fullflashes | verified (fullflash) |
| 19 | **The check digit** (`FUN_a0d5d514`, A0D5D514, with a table at [A0D5D614]) is the standard Luhn digit: it is computed and stored as << 4 in byte 7 before the stock encrypts. FW89 accepts a copy only when its checksums hold, all 14 nibbles are digits and byte 7 is the Luhn digit << 4. | el71 | Ghidra /EL71; the fullflashes | verified (fullflash) |
| 20 | **Where the tables and keys are**: the round function's two literal loads (fact 17) give the tables; the keys are 8 runs of `mov r0,#k` (E3A010kk), `add r0,sp,#0xC` (E28D000C, A's buffer) or `mov r0,sp` (E1A0000D, B's), and a `bl` to the round function. Found that way in EL71v45 (keys at 0xD5D340, round 0xD5D244, tables 0xFF4B0C), E71v45 (0xD50B9C, 0xD50AA0, 0xFE3B28), S75v40lg1 (0xD68CC4, 0xD68BC8, 0xFFC71C), S68v52 (0xBAD6F8, 0xBAD5FC, 0xD7C6EC) and S66v34 (0x3AA64, 0x3A968, 0x5292C) (file offsets). The tables and keys are the same in all five (one SHA-256 over HI, LO and the keys, kept in `tools/imei_cipher.py` to refuse anything else). | el71, e71, s75, s68, s66 | `tools/imei_cipher.py` on the fullflashes | verified (fullflash) |
| 21 | **The emulator** (pmb887x-emu `src/siemens/crypto.cpp`, `fullflash.cpp`, GPL-2, read to cross-check only) reads the same two blocks for its identity, the bootcore's first, then 76, then 5009. | — | pmb887x-emu sources | cross-check |
| 14 | **On the owner's EL71** (Intel flash, `otp pr1, cfi 0200`) `*#06#` shows the IMEI on the phone's label: owner, 2026-12-11, "*#06# is showing the right IMEI". | el71 | owner's hardware run | verified (hardware) |

## Validation in FW89

`platform/imei` turns the 8 bytes into a 15-digit IMEI, or says why it can't:
- **blank:** the 7 bytes are all 0xFF (fact 3);
- **not BCD:** a nibble of the 7 bytes is above 9 (fact 3);
- **check digit:** byte 7 is `0xFd` with d a digit that is not the Luhn digit of the 14. The stock
  never reads byte 7 (fact 2) and the emulator leaves it 0xFF; any other value of byte 7 is
  ignored;
- **not read:** the boot found no CFI die on CS0, or a command set without an OTP read.

Then, when the OTP gave none, the EEPROM (facts 15–19, `platform_imei_eeprom_decode()`): EELITE
76, else EEFULL 5009, each with its reason when it fails (`no block`, `bad block` (not 10 bytes
of version 0), `checksum`, `not bcd`, `check digit wrong`, `no cipher` when the build had no
fullflash to take the cipher from). The result and its source are kept for the whole run
(`platform_imei_from()`): the IMEI unlocks transmit as the OTP's does (D38), About shows it with
its source (`… (eeprom 76)`), and services/telephony prints `telephony: imei <digits> (eeprom
76)` when it doesn't come from the OTP.

The 15th digit is the Luhn check digit of the 14 (3GPP TS 23.003, section 6.2.1).

Every image prints the result in its boot banner, before NuttX starts (`platform_imei_line()`):

```
imei: 490154203237518 (otp pr1, cfi 0200)
imei: 490154203237518 (eeprom 76; otp blank; otp pr1, cfi 0200, ffffffffffffffff)
imei: unknown (otp blank; eeprom no block; otp pr1, cfi 0001, ffffffffffffffff)
```

`pr1` is the Intel/ST protection register, `secsi` the AMD Secured Silicon sector, `none` no read;
the unknown line carries the 8 bytes for a report (they are the phone's IMEI: share them
privately). About shows the IMEI or "Unknown"; services/telephony puts it in the stack's
configuration, or the test IMEI 358900000000890 when it is unknown (`telephony: imei unknown
(<why>), using the test IMEI ...`). That test IMEI is not Luhn-valid itself (its check digit
would be 2); it is the stack's old fixed value, kept as it was.

In the emulator the OTP holds what `--siemens-imei`/`--siemens-esn` give, else a sidecar's
identity, else the emulator's default (IMEI 490154203237518, ESN 12345678) when it can't identify
the flash, which is always so for an FW89 image (its firmware slot is replaced; pmb887x-emu
`src/main.cpp`, the `--siemens-*` options and `recoverOtp`). FW89 needs no `.esn` sidecar.
`test/emu/imei_test.py` passes the test IMEI 001010123456780 (test TAC 00101).

## Open questions

- On a real phone: does PR1 read the same through partition 0 as through partition 15 on the
  S75's Intel 0089:880D (the stock uses 15, FW89 partition 0; the Intel L18 family's identifier
  space is the same in every partition)? The owner's S75 has the Spansion part, so this is open
  only for an Intel S75.
- Whether the factory locks PR1 group 0 or 1 (the stock tests bit 1 of the lock word). FW89 doesn't
  need the lock state.
