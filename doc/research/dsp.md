# The DSP

Sources:
- `/workspace/pmb887x-emu/new-doc/siemens_community_docs/pmb887x-dev_rom_dsp_0801.md` (mask ROM
  0801 commands);
- `pmb887x-dev_rom_dsp_el71_README.md` (EL71 startup streams), with full Teak listings next to
  them;
- the bsp's hardware-validated DSP tests in `/workspace/pmb887x-emu/bsp/unit/dsp/`, especially
  `audio/board/siemens/el71.c` and `commands.h`;
- `/workspace/pmb887x-emu/bsp/lib/data/pmb8876.cfg`;
- the PMB7870 DSP firmware manual (`/workspace/TgSorted/3-reference/manuals/`).

## The core

- **Core:** a CEVA TeakLite with a factory mask ROM. Revision 0801 on the emulated EL71; the
  EL71 firmware also handles 0800.
- **Program RAM:** P:0x0000–0x1FFF, 8k words (`pmb8876.cfg` line 43). The mask ROM sits above
  it.
- **Shared RAM:** the ARM and the DSP exchange commands and data through it; communication
  flags and interrupts signal in both directions.
- **Emulation:** pmb887x-emu runs the DSP at instruction level with the real mask ROM (see
  [emulator.md](emulator.md)). The bsp's `dsp-lle-*` tests check the emulation against hardware.

## Boot

After reset the DSP waits in a boot loop. The ARM writes records starting at Shared RAM word
`SM_BOOT_DATA = 0x002`, sets flag 0 and raises DSP interrupt 0.

| ID | Record | Effect |
|---|---|---|
| 0 PLOAD | `0, P-addr, len, words…` | Copy up to 507 words into program space |
| 1 DLOAD | `1, D-addr, len, words…` | Copy up to 507 words into data space |
| 2 BRANCH | `2, P-addr` | Start the startup firmware |
| 3 PREAD / 4 DREAD | `n, addr, len` | Read back |
| 5 FAST | `5` | Resume after PW_DOWN |

### The startup stream

The stock firmware sends a startup stream of PLOAD, DLOAD and BRANCH records from flash. It
patches program RAM and sets the runtime-command trampolines.

| Mask | EL71 address | PLOAD | DLOAD | Entry |
|---|---|---|---|---|
| 0800 | A0C82E44 | 1646 words | 93 words | P:0020 |
| 0801 | A0C83C18 | 6809 words | 452 words | P:0020 |

- Extraction tool: `/workspace/pmb887x-emu/bsp/tools/dsp/extract_dsp_firmware.pl --address
  0xA0C83C18 --out DIR EL71.bin`.
- FW89 uses this stream permanently and adds its own records after it (decision D12). It is
  Siemens code: extract it from the user's fullflash at build time and never commit it. The bsp
  commits such streams as `bsp/unit/dsp/hle/user-rom-*.inc`; FW89 must not reference those files.
- **Free program RAM:** about 1.3k of the 8k words are left after the 0801 stream (inference from
  the stream size; the exact free map is spike S0.2's job).
- **Stock stream on the S75:** the S75 has the same mask ROM 0801 (`siemens-sg2-x75.toml`), but
  its stream's address and contents are unknown, and so is its audio command sequence: the bsp's
  audio tests have no S75 board (S0.2 finds both). The S75's own firmware has an MP3 player, so
  its stream very likely carries a PCM path. It may use different command IDs from the EL71's
  (x75 platform branch), hence per-board DSP "personalities".
- **Stock stream on the S68 (later):** its own firmware has no MP3/AAC player, so its stream may
  lack these routes. Fallbacks:
  - the EL71 stream (same mask 0801; SE89 runs EL71 audio on an S68);
  - FW89's own routes.

## Runtime commands

- **Pipes:** three equal pipes at Shared RAM words 0x005, 0x021 and 0x03D. `pipe[0]` is the
  command, the parameters follow. The ARM sets the pipe's flag and raises DSP interrupt 0, 1
  or 2.
- **Acknowledgement:** the DSP writes `-command` on acceptance, 0 on rejection.
- **Routing:**
  - IDs 1–34 and 67 go to fixed mask-ROM handlers: modem, voiceband, tones, gains, hands-free,
    `PW_DOWN`, and `WRITE_DSP`/`READ_DSP`/`WRITE_PROG` memory copies.
  - IDs 35–66 go through program-RAM trampolines at P:1FC0–P:1FFE, so the startup stream decides
    what they do.

### What the EL71 actually uses

The PMB7870 manual's names for IDs 41–45 (MP3, SYNTH, AUDIOPOSTPROC, PCMPLAY) **do not describe
the EL71**. The bsp's hardware-validated EL71 driver (`unit/dsp/audio/board/siemens/commands.h`,
`el71.c`) uses:

| ID | EL71 meaning | Used for |
|---|---|---|
| 25 | DCONF_AUX | auxiliary mixer setup |
| 37 | DCONF_2S | I2S/audio-path profiles |
| 40 | DSET_VOL | volume |
| 41 | DSET_SCAL | scaling (sent as `{0x2000, 0x2000}`) |
| 42 | DSET_MIC_MODE | microphone mode |
| 43 | DCONF_JTAB | job table: a graph of processing blocks such as biquads |
| 44 | DCONF_LIB | library configuration |
| 45 | DCONF_PCMA | PCM player: `{0x0240 or 0x0280, 0xD6DB, …}`, block size and buffer at D:D6DB |
| 49, 50 | USER_15, USER_14 | EL71-specific |

So the DSP plays PCM written by the ARM, with volume, scaling and a configurable processing graph,
into I2S2 and the PMIC DAC.

The validated EL71 configuration (`el71.c`, lines 320–340):
- I2S output at 44,100 Hz, in 640-word blocks at D:D6DB.
- One channel in the test.
- Completion flag BIT(8).
- The voiceband/AFE path runs at 8,000 Hz.

Whether stereo works on this path is open (S0.2).

There is **no evidence of an MP3 or AAC decoder in the DSP**. The stock firmware decodes MP3 and
AAC on the ARM with PacketVideo ([stock-firmware.md](stock-firmware.md)). Whether the voice-memo
path decodes AMR on the DSP is an open question for S0.2.

## Running FW89 code on the DSP

- **Loading:**
  - extra PLOAD records after the stock stream, or WRITE_PROG at run time (overlays);
  - user-extension trampolines 53–66 are unused by the EL71 stream, so FW89 can route its own
    command IDs there.
- **Toolchain:**
  - the bsp's Perl assembler (`bsp/unit/dsp/DspAsm.pm`, `DspLayout.pm`, `TeakTools.pm`), used
    for its DSP tests;
  - Teakra (MIT; a TeakLite II emulator and disassembler, vendored at
    `/workspace/pmb887x-emu/build-minimal/subprojects/teakra`);
  - an LLVM backend for Teak (for the 3DS's TeakLite II; the PMB887x has the original TeakLite,
    so instruction-set differences must be checked).
  - Spike S0.3 chooses.
- **Budget:** FLAC is the first DSP decoder candidate (integer-only, simple); others follow as
  the program-RAM budget allows (decision D11).
