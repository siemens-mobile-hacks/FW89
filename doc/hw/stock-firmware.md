# Structure of the stock EL71 firmware

An orientation map for reading the stock EL71v45 firmware in Ghidra: its kernel, tasks, boot order
and where each component lies. It names addresses and roles; it is never a source of code
([../decisions.md](../decisions.md) D14). The detailed facts are in the topic documents of this
directory.

Sources: the Ghidra program /es89/EL71 (`/workspace/es89/EL71.gzf`, a 2022 EL71v45 dump),
cross-checked against the clean images `/workspace/es89/EL71v45.bin` and
`/workspace/es89/S68v52.bin`. **The analysed dump is patched:** an ELF loader around
A006xxxx–A007xxxx, data at A13D0000, a helper at A0084000 (0xFF in the clean image) that the clock
code at A054E788 calls, and user ELFs in its FFS. None of that is Siemens code: compare a surprising
finding with the clean image.

## Summary

- **Build:** one image built with ARM RVCT for Infineon's "x75" platform. There are no source file
  names for the OS, the drivers and the GSM stack; there are 1,446 source path strings for the rest.
- **Kernel:** Mentor Nucleus PLUS ("Copyright MGC 2004 - Nucleus PLUS - Integrator RVCT v. 1.15" at
  A00A341D; the NU_* API at A009C624–A00A2D68). Drivers use Nucleus's LISR → HISR pattern. The MMU
  is used, but only for a flat map with cache attributes plus a heap window at 0xAC000000.
- **Siemens layers on top:**
  - *GBS/MOPI:* a process group is one Nucleus task with a mailbox; a process is a message handler
    addressed by CEPID (group << 8 | member). Calls: `GBS_SendMessage` A0091EAA, `GBS_StartTimer`
    A009258A.
  - *CSM:* state machines for the UI.
  - *GUI:* objects, `CreateGUI` A09592B2.

## Boot sequence (stock)

1. **Reset stub** at A0090000: system and EBU registers, SRAM stacks with canaries, mode stacks.
2. **`init_ram`** A07FCAA8: watchdog, `clock_initialize_domains`, copy SRAM code, SDRAM init
   (`ebu_init1__`), `.data` and `.bss`.
3. **FUN_a0548798:** TCM regions and vectors, copy RAM code, MMU and caches (FUN_a05467a4, page
   table in SRAM at 0x8C000), `setup_irq` A054857C, C library init.
4. **MODEMAN task:** walks a startup table of about 90 callbacks in four phases (A008E3F0). That
   creates the task groups, the file system, the GSM stack and the UI.

**Exception vectors:**
- Live in TCM: reset → A0090000, IRQ → 0x1C8, FIQ → 0xE0, SWI → 0x278.
- The SVC mode stacks are at SRAM 0x8224C–0x83A4C.

The state the bootcore leaves at the jump is in [boot-handover.md](boot-handover.md).

## Task groups

| Group | Task | Hosts |
|---|---|---|
| 0x40 | T_ICL0 | GSM stack (CC, MM, RR, SMS, GPRS GMM/SM/LLC/RLC/MAC/SNDCP), many services |
| 0x41 | T_FS | File system |
| 0x42 | T_MMIMN | Main UI (32 KiB stack) |
| 0x43 | T_MMIMSC | Other UI |
| 0x44 | T_RAP | Applications |
| 0x76 | T_LPRIO | Low priority |
| 0xFF | T_TRACL | Tracer |

Plain Nucleus tasks: MODEMAN, MMCI, FFS manager, timers.

## Layers and components

| Area | Where | Notes |
|---|---|---|
| Display | `dif_*` A0608A18–A060B434 | Panel drivers JBT6K71 (A077DF8C) and L5F30539 (A0780944) |
| Keypad | IRQ handlers A0517F30, A0518044 | — |
| PMIC | `PASIC_*` A04FB79C | ADC `amc_*` A01AF878–A01B30D4 |
| USB, MMC, I2C, RTC | `usb_hal_*` A04C9D40, `MMCI_*` A04E1294, A04F956C, A057BAF4 | — |
| Clocks | `clock_*` A054E644 | — |
| Audio routing | A04B33E0, A0510C6A | — |
| DSP | `dsp_select_startup_firmware` A098569C, `dsp_send_runtime_command` A098602A | [dsp-boot.md](dsp-boot.md) |
| GSM layer 1 | A0984836, A0A6BD5A–A0A78898, A0B1FD7A–A0BB1CF0 | Runs on the ARM, drives the TPU and the DSP |
| GSM layers 2/3 and GPRS | about A0D33000–A0E32000 | — |
| Media | PacketVideo decoder nodes on the ARM (`pvmf_mp3dec_node.cpp` A1192E54, aacdec A116DBB4, avcdec A1184984; MPEG-4 Part 2 and H.263 `PVMFVideoDecNode`, its messages from A11B8304) | MIDI is synthesised on the DSP from a wavetable bank in the ARM flash; the ARM (`midi_player_*` A06E36E4) parses the file and sends synth records ([dsp-midi.md](dsp-midi.md)) |
| Java | Sun "CLDC HotSpot VM" (A0A9661C), MIDP 2.0, `csrc/core/jam*.c`; DoJa also present | — |
| Browser | Openwave UP.Browser 7.1 "Magellan" with OpenSSL | — |
| Bluetooth | In-house stack `implementation/btoothf/*` (A08C3BD8–A092C734), HCI over a UART | — |
| FFS | A04F3070–A0573218, `sys_open` A056E674 | — |
| EEPROM | EEFULL A04EC764–A04EDC28, EELITE A04EDF54–A04EF194 | — |
| AT commands, BFC protocol | `AT_*` A08BB0D0–A0917F7C, `BFC_*` A04C3D2C–A04C6610 | — |

**Third-party copyright strings:**
- Nucleus PLUS (A00A341D)
- Openwave (A076CF8C)
- Sun (A0C6DC94)
- libpng 1.2.7 (A019E5EC)
- zlib (A0C8F358)
- IJG libjpeg (A10B50F6)
- Tegic T9 (A09E24F0)
- "Gipsy Soft" protocol stack for CSD/fax (A0C6042F)
- PacketVideo (no vendor string)

## UI ↔ GSM boundary

There is a message boundary, but it is not strict. The UI talks to adaptation-layer processes:
- CCAL/MSMAL: calls, DTMF, supplementary services, USSD
- MMAL
- SMSAL/EMSAL: SMS
- AOC_AL, LCS_AL, pb_proxy, CBS

Those in turn talk to the stack's entities (MSMCall, MM, RR, SMS). The adaptation layer serves
several clients by CEPID: the UI, AT, SAT and Java.

The UI also calls adaptation code directly and reads shared globals. For example, `MakeVoiceCall`
A0930B10 runs code synchronously and then posts message 0x6027. So the stock's GSM core can't be
reused under another UI through messages alone (D1).

## Model differences

S68v52 is the same platform branch as the EL71:
- build tags "m75i14#main_1.0_V79.28.4" and "M_polaremea_TH";
- same reset stub, build-info location, FFS descriptor location and EELITE block.

What differs:
- every address;
- the LCD drivers;
- the language and resource packs;
- the FFS start;
- features: PacketVideo, the IMPS client and LiveCast are EL71-only.

## Not determined

- The Nucleus scheduler entry.
- The full startup order and the complete process list.
- The vendor of the IMPS client.
