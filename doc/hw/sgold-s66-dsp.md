# S66 DSP startup

Source: the Cingular S66 control in [sgold-flash.md](sgold-flash.md)
under pmb887x-emu, device siemens-s66, no SIM, GSM off, timed IO trace
of DSP, CGU and SCU. All addresses below are hexadecimal. Capture times
are seconds of guest time. No image or stream is distributed here.

1. At 0.652077115 CGU_CON2 (F45000AC) is 2000E122, DSP on the PLL, as
   at the end of the FW89 SGOLD clock sequence. The stock DSP starts
   without changing that clock. At 0.914263079 A0C4A474 writes 100 to
   DSP_CLC (F6000000). A0C4A428/2E clears SCU_DSP_INT (F4400030).
   A12722BA/E8 waits for DSP_COM_STATUS (F6000024) bit 0 to clear,
   then at 0.914276097 A0C4A438 reads 0602 at F6001000.
2. A0C4A336/33C/356 write the type, word address and count to F6001004,
   F6001006 and F6001008 using halfword stores. A0C4A37E transfers
   consecutive halfwords starting at F600100A. A0C4A3AA sets bit 0 at
   DSP_COM_SET (F600001C), A0C4A3AE/B2 pulses SCU_DSP_INT 1 then 0,
   and A0C4A3B4 waits for status bit 0 to clear. Type 2 has address only.
3. Parsing the bytes at A11A8886 up to A11AAC6E exclusive as the existing
   little-endian DSP stream gives 16 program loads of 256 words covering
   0000–0FFF, four data loads (51DB/152 words, 527C/60, 5F3B/168,
   FEC2/58), and the branch to 0020. Counts are decimal. All 4596 words
   including headers exactly match the transfers from the four PCs above.
   SHA-256 of the 9192 bytes is
   `63b53f6e21d9670d38a3f469e773bbbefae2bc24cb6849e6f74910ff866a6fce`.
   The two-window FW89 package leaves this part of the user's own
   flash intact. Reject any other stream or mask before sending records.
4. The stock branch submission was at 0.914908909 and the flag was clear
   at 0.914971743. A082C336 then clears 768 shared halfwords from
   F6001000 to F60015FE inclusive. A142AF28–A142AF30 fill the last
   parameters of the first command. A10C0DC2/C6/CA signals it as above.
   A12723CA reads FFFB at F600100A after sending command 5 there.
   A boot flag acknowledgement alone does not qualify the later command
   mailbox, PCM, power-down or any audio route.

A run of the S66 application image with the preserved control and the
same flags gave an identical sequence of 5,429 writes to the DSP and
SCU_DSP_INT through the end of the shared clear. Compare address and
value in order, beginning at the first DSP_CLC write. The mask, each
record and branch acknowledged, and javad, mediad and the UI started.

## Speaker and audio transfer evidence

Stock S66 on the same emulator, virtual SIM, GSM off, WAV capture, timed
DSP, SCU, GPIO and PMIC traces. Ghidra 12.1.3 read-only, ARMv5T Thumb at
A10C09A0–A10C0B80, A10C0DA0–A10C0DF0, A0A24530–A0A24890 and
A1044E20–A1044E80. A new synthetic FFS volume in the disposable emulator
copy carried mono 440 Hz tones. The original control stayed unchanged.

* A stock AMR triggered flag 2000 at A10C0B54. All eight stock WAVs are
  IMA ADPCM. The stock player refused three generated PCM16 WAVs. It
  accepted generated IMA WAVs at 8 and 16 kHz, block size 256, 505 samples
  per block, a 20-byte fmt and a 4-byte fact chunk directly before data.
  The capture has a sustained 440 Hz peak. A WAV test does not establish
  a raw PCM transfer path.
* A10C0AC2–A10C0AF0 puts command 2D in F6001042 with eight halfword
  arguments through F6001052. At 46.229422 the setup for the generated
  16 kHz tone is 0140,507D,1,0,0,0,4035,3E80. The stop command at 57.608587
  is 0240,DA2D,0,0,0,0,0,1F40. A10C0DC2/C6/CA sets DSP_COM_SET to 2 and
  pulses SCU_DSP_INT 2 then 0, with a flag wait at A12723E6. The second
  audio mailbox at F600107A uses bit 4 (mask 0004).
* A10C0918 command 25 takes 11 arguments during output setup, observed
  000C,1,0,0047,1020,0659,1020,0659,0015,0710,0808. At 46.231434,
  after priming the first buffer, A10C0BF4 sends command 25 on the second
  mailbox with argument 3 changed to 3. It returns to 0 at 57.608169.
  A10C0A18 sets 2A with 0 during output, 1 on stop. A10C09C0 sets 28
  with 4000,0,5,5 and on stop 0,0,5,1. A10C09F4 sets 29 with 1B7A,2000.
  Stock also loads tuning coefficients through 2B and 2C. No coefficients
  from the control are distributed with FW89.
* A0A24560 selects 60 hex halfwords. A082C328 copies blocks to F600145A
  through F6001518. A10C0B54 sets DSP_COM_SET to 0200 without pulsing
  SCU_DSP_INT. DSP interrupt 1 uses F44000D4 (1000 enabled at A1044D84,
  7000 acknowledging at A1044E58). The first interrupt followed 3.34 ms
  after priming. Refill repeats every 20 ms. Each block has four 24-word
  slots. For 16 kHz each carries 20 payload words of IMA nibbles.
  A slot starting a WAV block has header 0,22, then the two-word
  predictor/index header and payload. A continuation uses FFFF,20.
  A boundary within a slot uses the position of the new header in words
  and length 22. Counts for 8 kHz were 12 and 10. These fields follow
  directly by matching the generated samples to the write stream.
* A100A04C/58 sets GPIO 31,32,33,34 (F430009C–F43000A8) for I2S:
  8500→2410, 8100→2001, 8500→2410, 8500→2410. Park at 0500,0100,0500,0500.
  See [speaker register evidence](pmic-stock-writes.md).

At 46.2283–46.2302 on the generated 16 kHz tone, the following additional
configuration precedes opening output. Numbers here are hexadecimal
except counts in words. A10C0A48 command 2B starts with length 1 and
selector 1. Its reply is not a conventional negative command ID. After
command 24 with three zero words and the 2D stop, A10C0918 command 25
uses 20 words found at A119D838. A10C0A9E command 2C takes 14 words
at A119D868. After command 29, two more 2C calls have 14 words each at
A11A04C2 and A119D96E. A second 2B with length 1 selector 1 precedes
2D start. The following 2B selectors in order are 6015,612F,6242,6343,
6446,6547,664A,6706,803F. Their lengths including the selector are
2,11,19,3,19,3,2,1,1. The long parameter lists match the user's preserved
NOR at A119FF2A, A119FF78 and A119FFA8. The clock configuration in
A10C0918 matches eleven words at A119E92E. Derive any tuning data
from this exact control and verify the range, never ship a table copy.

For the Cingular control the retained parameter interval
A119D838–A11A04DE (exclusive end) hashes to SHA-256
`7a399ec7c11c4d655f1b3e1d5423ebf3fbb0ce1b0ef11db410b86c9d15f10726`.
The one-word parameters for selectors 6015 and 664A match A119FF24 and
A119EAB4 respectively. These are matching values, without evidence
that the stock caller reads these particular addresses. Replaying the
sequence in the emulator produces a negative command ID even for 2B
once its busy bit clears. Require this acknowledgement on every command.

A temporary caller of `sgold_ima_start` supplied 100 generated packets,
waited 45 ms after the final refill and called `sgold_ima_stop`. Repeating
in the same boot returned success on both starts and stops, 100 packets
each. The emulator WAV capture downmixed to 8 kHz mono had a 440 Hz peak
in all eight full half-second FFT windows, mean −19.7 dB and peak −15.5 dB.
The emulator's NOR copy matched the installation after shutdown. This
validates only the 16 kHz mono packet path. There is no boot tone or test
payload in the release. The player integration below was tested separately.

## S66 player output

The firmware encoder follows the generated control's 505-sample IMA
blocks. Each block carries one predictor and 126 four-nibble words.
Every fourth predictor displaces a word in the next slot. The first
DSP request can arrive in 3 ms, before the resampler is ready. Priming
four packets prevented the silence inserted by an empty queue on 8 kHz
input. Reconstructing the caller's 96-word buffers from the DSP IO trace
showed two such gaps after an initial single-packet prime. A 44.1 kHz
stereo MP3 initially took four seconds to play three seconds of audio.
Mixing to mono before resampling brought that down to 3.001 seconds.

The four-track Cingular emulator run measured the following intervals
between PMIC 50=83 and 50=B9. The test analyses half-second windows of
the captured audio after conversion to 8 kHz mono. It requires at least
four windows per input to have their strongest bin at the target
frequency and over 99% of power within 4 Hz of it.

| Input | Frequency | Speaker enabled |
| --- | ---: | ---: |
| 16 kHz PCM WAV, right only | 440 Hz | 3.000 s |
| 8 kHz PCM WAV, mono | 660 Hz | 2.994 s |
| 44.1 kHz MP3, left only | 520 Hz | 3.001 s |
| 48 kHz PCM WAV, mono | 780 Hz | 2.996 s |

Files also played two generated IMA WAVs at 8 and 16 kHz. The player
showed pause and resumed with the center key. These are emulator results
for the speaker path with the S66 Cingular tables. They do not qualify
the headset, MIDI or actual acoustic levels.

## Cable library and AMR

The Cingular control has 25 AMR files, 8 WAV files and 23 MIDI files in
the stock Sounds directory. On S66 RAM build `f9b7ecd5` the library
offered all 56. Its speaker backend has no MIDI synthesizer. The S66 RAM
filter excludes MIDI from playback in Files, folder queues and the index.
The library screen in the RAM test therefore expects 33 tracks.

On the same unfiltered build, opening the first AMR file from Files in
the emulator enabled the speaker at 60.740 s (PMIC 50 = 83). Manual
shutdown muted it at 68.772 s (50 = B9) then requested power off at
69.544 s (0E = 14). The console reported no playback errors and the
emulated flash stayed byte-identical. Audio capture was disabled for
this check. Only generated tones were used for waveform measurements.

## Cable boot at 26 MHz

The BSP PMB8875 speaker test in
`unit/dsp/audio/board/siemens/siemens.c`, `audio_board_configure_clocks`,
uses the 104 MHz PLL for DSP and mixed signal. It bounds the lock wait
at 100 ms, releases PLL bypass, then selects PLL in CGU_CON2 bits 2–0
and 29–28. The [stock clock trace](sgold-startup.md) also passes through
20000002 in F45000AC. The other clock selectors need no change.

The siemens-s66 cable preflight in the emulator reports CGU_OSC F45000A0
= 01070001, CGU_CON1 F45000A8 and CGU_CON2 F45000AC both zero.
The PLL is already powered at 26 × (7+1)/(1+1) = 104 MHz. Confirm lock
at F45000B0 bit 13 and keep AHB, CPU, FPI and EBU on their oscillator
settings. After accepting the exact DSP stream, only PLL bypass and the
two DSP-related selectors need changing. A locked 104 MHz PLL with both
selectors already set needs no writes. An unexpected clock configuration
prevents audio startup and leaves the rest of FW89 available.

## RAM speaker acceptance

The S66 RAM test uses a private Cingular control with four generated
three-second files in the disposable stock Sounds volume. The original
phone data stays untouched. Run `test/emu/sgold_audio.py --board s66
--name s66-music --ram --no-build` after building the release payload.
Use `--boost` in a separate emulator run to select and confirm 208 MHz.
For the 26 MHz fallback test payload use `--low-rate` instead.

At minimum RAM volume the 16-bit WAV capture peaked at only eight sample
units. The test presses the volume-up key eight times before playback,
without changing the firmware default. An indexed folder may advance to
the next track without disabling the speaker. The test checks the combined
enabled time at PMIC register 50, the order of 83/B9 switches and the
captured spectrum. Each tone must have at least four half-second windows
with more than 99% power within 4 Hz of its expected peak.

| S66 emulator run on 2026-12-13 | Inputs | Speaker enabled |
| --- | --- | ---: |
| 104 MHz, f9b7ecd5 | 16 and 8 kHz WAV, 44.1 kHz stereo MP3 at 128 kbit/s, 48 kHz WAV | 11.996 s |
| 208 MHz, f9b7ecd5, user confirmation in emulator | Same full-rate playlist | 11.998 s |
| 26 MHz, guard rejection test copy of f9b7ecd5 | Same first two files, 16 kHz mono MP3 at 32 kbit/s and 16 kHz mono WAV | 12.000 s |

All three captures passed at 440, 660, 520 and 780 Hz and the entire
post-run NOR copy was byte-identical to its input. The 26 MHz trace shows
only the following two CGU writes, at 51.289098046 s and 51.289098084 s.
F45000A0 received 01070101 and F45000AC received 20000002. The 208 MHz
run additionally selected phase 2 at F45000A8 with 00420002 before
playback. The integrated output is always 16 kHz mono.

An earlier 26 MHz trial took 9.98 s for the 3 s stereo MP3 at 44.1 kHz
and 3.34 s for the 3 s WAV at 48 kHz. Use the low-rate fixtures for a
real-time check at that CPU speed. These emulator measurements establish
neither the acoustic level of a physical speaker nor silicon stability
above the rated clock.

## Handset speaker results, 2026-12-13

On the owner's S66 (hwid 333, cable RAM boot at 26 MHz) the generic
`read_bytes()` I²C read of PMIC register 00 failed on every attempt,
so the speaker never switched on and playback failed with -EIO. The S66
polling transfer `s66_transfer()`, which the backlight already used,
works. The speaker path now uses it for the ID read, the eight route
writes and the readback
([emulator gap](../emu-gaps/2026-12-13-s66-i2c-generic-read.md)).

With a weak battery the phone switched off silently within about a
second of the speaker route starting (`s66-diag-2` to `-5` logs). Polled
traces showed the CPU clock switch completing and then everything,
timer interrupt included, stopping at once. That points to power loss,
not a hang. With a better battery
(`FW89-hw/logs/s66-diag-8.log`) five plays ran with every DSP command
acknowledged, 50–52 refill interrupts per second, 50=83 on and 50=B9
off, no write errors, and normal power-off. Use a well-charged, healthy
cell for speaker tests.

## Stock MIDI, 2026-12-17

The Cingular control under the emulator (siemens-s66, virtual SIM, GSM off,
`--trace-io DSP,PMIC,CGU,SCU --trace-time`) played the stock file
"Siemens mobile.mid" from My Media → Audio → Cosmos at 159.74 s. The
0602 DSP synthesises MIDI itself, as the 0801 does on SGOLD2
([dsp-midi.md](dsp-midi.md)), but with its own data and record format.
Times are seconds of guest time, values hexadecimal.

1. At 160.0259 A082DBB8 selects the DSP clock (CGU_CON2 1000E177 →
   2000E172, DSP_CLKSEL PLL). The speaker route is the PCM one
   (PMIC 5B/5C = 72, 5A = 03, 52 = 72, 4F = 03, 42 = 02, 50 = 83) except
   **59 = 60**: DAC rate 6, the 32 kHz family. The PCM path uses 30.
2. The mailbox set-up is the PCM sequence above with **command 2D
   `0280 51BD 0001 0 0 0 403A 7D00`** (640-word blocks, 32,000 Hz) instead
   of `0140 507D … 4035 3E80`. Second-mailbox command 25 then carries
   `0003 0001 000C` after the eleven clock words, at 160.0975.
3. **Synth data download.** FUN_a0ab9d8c and FUN_a0aba4ac write 0xFFFF,
   then 80FF/00FF (the first chunk with bit 15) to F600151A (shared word
   0x28D), copy up to 255 words to F600151C and send command 33. 21 full
   chunks and one of 0x8A words, 5,493 words in all, at 160.0835–160.0862.
   The words look like waveforms and are **not stored verbatim in the
   flash**: no 16-byte piece of them occurs in the fullflash. The stock
   builds them at run time (from an unidentified source).
4. **Frames.** FUN_a0ab9adc writes four 64-word lanes at F600151A,
   F600159A, F600161A and F600169A (shared words 0x28D, 0x2CD, 0x30D,
   0x34D) every 20 ms and sets DSP_COM_SET 0400 at A10C0B54, as on SGOLD2.
   An empty lane is **C4CC** (SGOLD2: B800). The lanes come from a
   pre-built stream of (32-bit time, length, record) entries.
5. **Records** differ from the 0801's: a key-on is an eight-word sub-command
   `14xx` with seven parameter words (for example `1401 1C35 7314 1C14 9004
   33FF F4F0 E2F1`), a key-off `04xx`, with bit 15 marking the last
   sub-command (`8405`). The low byte steps by four per voice (01, 05, 09,
   0D…). The parameter words were not decoded.
6. While MIDI plays the idle routine (A14B78B0) waits at 52 MHz
   (CON2 1000F177, divider bits 1100) instead of 26 MHz: see
   [sgold-s66-clocks.md](sgold-s66-clocks.md).

FW89 does not drive this synth: items 3 and 5 would need the stock's data
builder and the 0602 record format. It plays MIDI with its own ARM synth
through the 16 kHz speaker path ([audiod.md](../audiod.md#midi)).

### Speaker response in the emulator

On the same route a mono 16 kHz WAV at 880 Hz, amplitude 3,500, captured
at a peak of about 16 (8 kHz mono), while 780 Hz at 12,000 captured at 940
and 660 Hz at 12,000 at 1,330. Whether the stock route tables really cut
above about 800 Hz, or the emulator's model does, was not checked; the
MIDI acceptance tone is therefore C5 (523 Hz).

### S65

The S65 stocks carry the same ARM side: the MIDI lane writer's code at A11A9AFC (sw58; A11A9924
on the earlier versions) and the mailbox command code at A13422C6 (A13405F6). The stock S65
(sw58) under `--device siemens-s65`, virtual SIM, started its key tones with the PCM command 2D
`0140 507D … 4035 3E80` (A13423E0–A13423F0) and the speaker route 5B/5C = 72, 5A = 03,
59 = 30, 52 = 72, 4F = 03, 42 = 02, 50 = 87, and 50 = B9 to switch it off: the S66's sequence,
with a different gain in register 50 (S66 media playback: 83).
