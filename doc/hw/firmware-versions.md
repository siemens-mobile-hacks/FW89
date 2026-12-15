# Stock firmware versions in the owner's fullflashes

## Summary

The owner keeps several hundred Siemens fullflashes and backups. `tools/fw_scan.py` reads each
one (read-only) and identifies the model, the software version and the bootcore. It also finds
the audio routing script ([audio-scripts.md](audio-scripts.md)) and the mask 0801 DSP startup
stream ([dsp-boot.md](dsp-boot.md)) the way FW89 finds them, and checks whether the script
interpreter is the EL71v45 code. This page lists what it found. It gives versions, addresses and
hashes only. Files are counted, never named: their names carry phone identifiers.

The result for FW89: every released EL71, S75 and S68 version in the collection runs the same
interpreter core as EL71v45. All dumps of one version agree on the script and the stream.
Eighteen versions of the three phones carry a script (with the owner's S68v31). The boards'
`[audio] script_sha256` now accept 17 of them, through 11 distinct scripts. Not accepted: S75
v24 (an older interpreter build) and the v00/v02 prototypes, which carry no script.

## Method

`tools/fw_scan.py scan DIR... --json OUT` and `tools/fw_scan.py summary OUT` (run 2026-12-12 over
the owner's two fullflash folders: 382 files of at least 1 MiB). The fields come from these places:

- **Container:** an x65flasher `.fbk` backup has a 16-byte header (`FBK\0`, u32 1, u32 base
  A0000000, u32 size) before the flash bytes. Every other file is a raw image from A0000000.
- **Bootcore:** the name at 0x870 or 0xC70 and the version at 0x200 or 0x1200, followed by
  `LS`. These are the places tools/fw89img and FW89's board detection read (D84).
- **Model record:** the model (16 bytes, NUL-padded) just before `SIEMENS` at 0x8FC80 on SGOLD
  and SGOLD2 images, or at 0x7FF80 on E-GOLD images. The language pack name (`lg1`, …) is 0x10
  before the model, and the software version byte is 0x30 before `SIEMENS`, read as hex: 0x45
  is v45.
- **Family:** the model's bsp board file (pmb887x-emu bsp `lib/data/board/siemens-*.toml`, the
  base it includes). If the model has none, the bootcore decides: BC65 is SGOLD, BC75 and BC85
  are SGOLD2.
- **Script:** `tools/audio_scripts.py find_scripts()`, hashed over the length in the firmware's
  own table, as fw89img does.
- **Stream:** a record chain from a 256-word PLOAD to P:0000 up to a BRANCH, with at least 4000
  program words, hashed as `[dsp] stream_sha256` is. The build's `tools/dsp_bundle.py` (`find_stream()`) uses this rule; the run-time `dsp_stream_search()` it replaced (D12, 2026-12-14) did too. The
  0800 stream starts with a short PLOAD to P:0006 and is not listed.
- **Code:** the EL71v45 interpreter core (A0510B00–A05123BD, from audio_routing_get_script_version
  to the end of audio_routing_get_selector_value) and the executor (A04B33E0–A04B383B) are
  placed in the file by exact 16-byte pieces. Each 128-byte block is aligned on its own, and the
  file's halfwords are compared with them. Both halves of a BL count as equal. The reference's
  literal-pool words (the targets of its PC-relative `ldr`) are left out. 100% means the same
  code apart from branch offsets and literal pools.

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | **Model record.** On SGOLD and SGOLD2 images the firmware keeps a record at 0x8FC00–0x8FC9F: build date and time strings at 0x8FC00 and 0x8FC30, a project name at 0x8FC20, the software version byte at 0x8FC50 (hex digits = version), the language pack at 0x8FC60, the model at 0x8FC70, `SIEMENS` at 0x8FC80. E-GOLD images have the same record ending at 0x7FF90. Checked on EL71v45, S75v40, S75v47, S68v52 and S68v31: 45, 40, 47, 52, 31. | all | the five known fullflashes; scan | verified |
| 2 | **Bootcores:** BC85/0300 on EL71, S68, C81, M81, M72 and the C68/C1F0/S120 prototypes; BC75/0202 on S75 and SL75 (BC75/0200 on some prototypes); BC65/0200 or 0202 on the SGOLD phones (one CX65 has the name BCORE65). | sgold2, sgold | scan | verified |
| 3 | **Within a version, every dump agrees:** the same script hash at the same address and the same 0801 stream hash, for all 103 SGOLD2 dumps with a model record. One EL71v45 firmware sits on a BC75 bootcore (an S75 converted to an EL71); its script and stream are the plain EL71v45 ones. | el71, s75, s68 | scan, `summary` | verified |
| 4 | **Interpreter core = EL71v45's** (100%) on EL71 v12–v45, S68 v38–v52, S75 v31–v52, SL75 v47–v52, C81 v33–v51, C81F v40, M81 v45–v51. An older build (95.6%) is on S75 v24 and v26, SL75 v24, C81 v00 and the C68 prototype; SL75 v16, EL71 v00 and S68 v02 have 80%, and the rest of the prototypes less. M72 v00 has the core (99.9%) but no script in this format. | sgold2 | scan | verified (code comparison) |
| 5 | **The executor differs slightly between the two SGOLD2 platforms:** 99.6–100% on the ELKA phones (EL71 v12 and later, S68 v38 and later) and 97.6% on the x75 phones (S75 v31 and later, SL75, C81, M81). The core of fact 4 is identical on both. Fact 5 of audio-scripts.md says the executor is byte-identical on EL71, S75 and S68 apart from offsets and pools; on the S75 about 2.4% of its halfwords (literal pools left out) differ. Which ones, and whether any opcode behaves differently, was not looked at. | s75 | scan | verified (count); meaning open |
| 6 | **The script header's version word grows with the software version:** EL71 v12 1F, v22 21, v31 22, v41 and v45 25; S68 v31 16, v38 1B, v47 and v52 1E; S75 v24 29, v26 to v32 2A, v35 2C, v40 2D, v42 to v52 2E. Word 1 (hardware ID): EL71 28, S68 24, S75 20, SL75 2E, C81 2C, M81 25, C68 2D. Versions that share the version word share the script: EL71 v41 = v45, S68 v47 = v52, S75 v42 and v52 = v47, S75 v26 = v31 = v32. | sgold2 | scan | verified |
| 7 | **Older 0801 streams follow dsp-boot.md fact 25:** S75 v31/v32 (= S68v31's stream), S75 v35, S75 v24 and EL71 v12 each have the same container layout as S75v40's or EL71v45's stream (the same DLOAD destinations, BRANCH P:0020, 34–36 records). Of the 32 trampolines at P:1FC0 only IDs 51 and 52, which point into the stream's own code, differ. The program ends earlier (P:1868–P:195C), and D-RAM differs in at most 5 of 452 words. EL71 v22 to v45 and S68 v38 to v52 share their phone's accepted stream. | el71, s75, s68 | `tools/fw_scan.py` stream records compared with S75v40 and EL71v45 | from stock data |
| 8 | **SGOLD (x65) firmware** (S65, CX65, CX70, CX75, C75, CF75, M75, SL65, …) holds the command names (`ASetAmpG`, `CallSubC`, `DConfJTab`, `ExtLSMic`), but no script with the format words 2, 22, 1, 4, and its code shares about 12% with the EL71v45 core. Its interpreter is another generation. | sgold | scan | verified |
| 9 | **The MIDI bank's address tells the EL71 version, and vkp patches can change the script.** The stock MIDI bank (dsp-midi.md fact 3, its SHA-256) is at 0xA086BA64 in all 12 EL71v45 dumps and in no other version (v41 0xA0869520, v31 0xA0865F68, v22 0xA085E084, v12 0xA085E238); each version has exactly one script candidate by the format words, at the address in the table below. Two speaker patches made for the owner's EL71v45 (2026-11-10/11, kept outside the repository: a speaker gain boost and a flat-speaker EQ cancel) rewrite the speaker's gain ladder at 0xA0817C24–0xA0817D1E, inside the v45 script (0xA081112E, 0x3836 words): the script's hash becomes 9e20ae11… or b6444af5… instead of c3151985…, so FW89 accepts no script in that firmware. Patch 10541 (SDHC) and FW89's card-boot vkp change nothing in it. | el71 | the dumps; the vkp files' addresses applied to EL71v45 and hashed | verified (data); which patch the owner's phone carries: open |

## EL71, S75 and S68 versions

"Dumps": files of that version. Hashes are SHA-256 prefixes; the full ones are in the boards'
lists. Code: interpreter core / executor (fact 4, 5).

| Phone | SW | Dumps | Script | Words | Hdr ver | Script hash | Accepted | 0801 stream | Stream hash | Accepted | Code |
|---|---|---|---|---|---|---|---|---|---|---|---|
| EL71 | v00 | 1 | none | | | | | A0C8D3CC | 79919284 | no | 80.0 / 81.3 |
| EL71 | v12 | 1 | A080135A | 0x37DA | 1F | 32112aad | yes (new) | A0C6EF1C | ad794220 | **no** (FW89 loads its own DSP code on the EL71: not checked against this stream) | 100 / 99.6 |
| EL71 | v22 | 1 | A08036BE | 0x37F1 | 21 | 98573ed4 | yes (new) | A0C70098 | e8c1e3dd | yes | 100 / 99.6 |
| EL71 | v31 | 1 | A080B5AE | 0x37F1 | 22 | e777eaa6 | yes (new) | A0C7B34C | e8c1e3dd | yes | 100 / 99.8 |
| EL71 | v41 | 8 | A080EC66 | 0x3836 | 25 | c3151985 | yes (= v45) | A0C8080C | e8c1e3dd | yes | 100 / 99.8 |
| EL71 | v45 | 12 | A081112E | 0x3836 | 25 | c3151985 | yes | A0C83C18 | e8c1e3dd | yes | 100 / 100 |
| S68 | v02 | 1 | none | | | | | A0C46F50 | e472d85f | no | 80.0 / 66.9 |
| S68 | v31 | (owner's) | A03BC952 | 0x3899 | 16 | 9f98e356 | yes | A0DB92FC | bd3e715d | yes | |
| S68 | v38 | 1 | A03BE772 | 0x38CB | 1B | e4e273bb | yes (new) | A0DBDEE8 | c7e5cd6a | yes | 100 / 99.6 |
| S68 | v47 | 1 | A03BD4EE | 0x3A13 | 1E | 1119f9c1 | yes (= v52) | A0DBD180 | c7e5cd6a | yes | 100 / 99.6 |
| S68 | v52 | 2 | A03BD822 | 0x3A13 | 1E | 1119f9c1 | yes | A0DBD9C4 | c7e5cd6a | yes | 100 / 99.6 |
| S75 | v24 | 1 | A03F67DE | 0x3AC4 | 29 | d4a86051 | **no** (older interpreter, fact 4) | A0CC4968 | 930f50c4 | no | 95.6 / 81.3 |
| S75 | v26 | 1 | A0DDB99E | 0x3B0F | 2A | d59399ea | (= v31) | A11B861C | bd3e715d | (= v31) | 95.6 / 81.3 |
| S75 | v31 | 1 | A03F8522 | 0x3B0F | 2A | d59399ea | yes (new) | A0CBB448 | bd3e715d | yes (new) | 100 / 97.6 |
| S75 | v32 | 3 | A03F8DA2 | 0x3B0F | 2A | d59399ea | yes (new) | A0CBC2E4 | bd3e715d | yes (new) | 100 / 97.6 |
| S75 | v35 | 3 | A03F9116 | 0x3B57 | 2C | b29f7426 | yes (new) | A0CBCB30 | 0b460f72 | yes (new) | 100 / 97.6 |
| S75 | v40 | 8 | A03F95E2 | 0x3B27 | 2D | 49a32346 | yes | A0CBF584 | c7e5cd6a | yes | 100 / 97.6 |
| S75 | v42 | 2 | A03F76FE | 0x3B90 | 2E | 7dc9f2a9 | yes (= v47) | A0CBBB74 | c7e5cd6a | yes | 100 / 97.6 |
| S75 | v47 | 11 | A03F8CF2 | 0x3B90 | 2E | 7dc9f2a9 | yes | A0CBE718 | c7e5cd6a | yes | 100 / 97.6 |
| S75 | v52 | 1 | A03F9252 | 0x3B90 | 2E | 7dc9f2a9 | yes (= v47) | A0CBF610 | c7e5cd6a | yes | 100 / 97.6 |

The S68v31 row is the owner's phone (dsp-boot.md fact 25, D85); the scanned folders hold no S68v31
dump. Each newly accepted script was cross-tested, `test/host/tools/test_route_script.py` with
`FW89_FULLFLASH_<B>` set to one dump of the version: 624 request sequences each, the C
interpreter and `audio_scripts.py` gave the same writes and commands (2026-12-12). EL71 v12, v22,
v31 and S68 v38 are single dumps. They are accepted because their scripts fit the version series
of fact 6, decode without errors in the cross-test and come with an unmodified interpreter.

## Other SGOLD2 models

| Model | SW | Dumps | Script | Hdr ver / HW ID | Code (core / executor) | 0801 stream |
|---|---|---|---|---|---|---|
| C81 | v00 | 2 | A0403ACE, 0x3B0A words | 7 / 2C | 95.6 / 81.3 | bd3e715d |
| C81 | v33 | 1 | A0404B9A, 0x3B52 | 9 / 2C | 100 / 97.6 | 0b460f72 |
| C81 | v37 | 1 | A0404E02, 0x3BE8 | B / 2C | 100 / 97.6 | c7e5cd6a |
| C81 | v51 | 11 | A040487A, 0x3C93 | E / 2C | 100 / 97.6 | c7e5cd6a |
| C81F | v40 | 1 | A0414EA2, 0x3BF3 | C / 2C | 100 / 97.6 | c7e5cd6a |
| M81 | v45 | 1 | A04076EA, 0x3BF3 | 2 / 25 | 100 / 97.6 | c7e5cd6a |
| M81 | v51 | 3 | A040489E, 0x3C93 | 4 / 25 | 100 / 97.6 | c7e5cd6a |
| SL75 | v00 | 4 | none | | 55.1 / 39.3 | four different (prototypes) |
| SL75 | v16 | 1 | none | | 80.0 / 81.3 | 29bd59f2 |
| SL75 | v24 | 1 | A03F8AA6, 0x3B3E | 25 / 2E | 95.6 / 81.3 | 930f50c4 |
| SL75 | v47 | 1 | A03FCACE, 0x3C0A | 2A / 2E | 100 / 97.6 | c7e5cd6a |
| SL75 | v52 | 2 | A03FD042, 0x3C0A | 2A / 2E | 100 / 97.6 | c7e5cd6a |
| M72 | v00 | 3 | none | | 99.9 / 72.7 | e8c1e3dd |
| C68 (prototype) | v00 | 4 | A0DFD112, 0x3AC4 | 6 / 2D | 95.6 / 81.3 | 930f50c4 |
| C1F0 (prototype) | v00 | 4 | none | | 59.5 / 68.5 | e472d85f, ef54f73d |
| S120 (prototype) | v00 | 1 | none | | 55.1 / 38.9 | 31d9b6e5, e472d85f |
| X75 (prototype) | v00 | 3 | none | | 19.2 / – | 1d30512b (one) |

No E71 or CL61 firmware is in the collection.

## The collection

382 files of at least 1 MiB (the rest are notes, ESN files and tools):

| Kind | Files | Models (files) |
|---|---|---|
| SGOLD2 | 104 | S75 31, EL71 23, C81 15 + C81F 1, SL75 9, S68 5, M81 4, M72 3, prototypes 12 (C1F0 4, C68 4, X75 3, S120 1) |
| SGOLD (x65) | 108 | S65 29, CX70 16, CX75 12, CF75 10, SL65 7, CX65 6, S66 6, C75 5, C65 4, SK65 4, C72 2, M75 2, ME75 2, C6V 1, M65 1, SP65 1 |
| E-GOLD and older | 69 | SX1 7, A3x 6, A70 6, A52 5, C3I 4, C55 4, A62 3, A75 3, C45 3, and 19 other models with 1–2 files |
| Bootcore but no firmware record | 12 | 11 with BC85 (erased, partial or with the record changed), 1 BCORE65 |
| Unidentified | 89 | no model record and no bootcore: mostly 6–16 MiB firmware files (`.fls` and similar, not fullflashes), a few partial or erased dumps |
