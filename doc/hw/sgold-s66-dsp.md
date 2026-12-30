# S66 DSP startup

The SGOLD phones' DSP (mask 0602): startup, speaker output in IMA ADPCM, AMR and the MIDI
synthesiser, as traced on the stock S66, with FW89's test results.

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
   Reject any other stream or mask before sending records.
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
  with 4000,0,5,5 and on stop 0,0,5,1. A10C09F4 sets 29 with the unit's
  calibration ([sgold-board-facts.md](sgold-board-facts.md) fact 41).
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
validates only the 16 kHz mono packet path. The player integration below was tested separately.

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
the stock Sounds directory.

On a RAM boot of the S66, opening the first AMR file from Files in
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

The S66 RAM test uses a private Cingular control with five generated
three-second files (WAV, MP3 and a MIDI file) in the disposable stock
Sounds volume. The original
phone data stays untouched. Run `test/emu/sgold_audio.py --board s66
--name s66-music --ram --no-build` after building the payload.
Without `--ram` it tests the flash image, also with `--board s65` or
`cx70`. Use `--boost` in a separate RAM run to select and confirm 208 MHz.
For the 26 MHz fallback test payload use `--low-rate` instead.

At minimum RAM volume the 16-bit WAV capture peaked at only eight sample
units. The test presses the volume-up key eight times before playback,
without changing the firmware default. An indexed folder may advance to
the next track without disabling the speaker. The test checks the combined
enabled time at PMIC register 50, whose value must be the amplifier's
step for the volume and then B9, and the captured spectrum. Each tone must
have at least four half-second windows with more than 98% power within
4 Hz of its expected peak (65% for the MIDI flute at 2093 Hz). The runs
below were made with the first four files, at 440, 660, 520 and 780 Hz.

| S66 emulator run | Inputs | Speaker enabled |
| --- | --- | ---: |
| 104 MHz | 16 and 8 kHz WAV, 44.1 kHz stereo MP3 at 128 kbit/s, 48 kHz WAV | 11.996 s |
| 208 MHz, confirmed by the user in the emulator | Same full-rate playlist | 11.998 s |
| 26 MHz, `--low-rate` | Same first two files, 16 kHz mono MP3 at 32 kbit/s and 16 kHz mono WAV | 12.000 s |

All three captures passed at 440, 660, 520 and 780 Hz and the entire
post-run NOR copy was byte-identical to its input. The test now checks
the NOR outside the stock FFS volumes, where FW89 keeps files of its own. The 26 MHz trace shows
only the following two CGU writes, at 51.289098046 s and 51.289098084 s.
F45000A0 received 01070101 and F45000AC received 20000002. The 208 MHz
run additionally selected phase 2 at F45000A8 with 00420002 before
playback. The PCM output is always 16 kHz mono; MIDI runs at 32 kHz.

At 26 MHz the player took 9.98 s for the 3 s stereo MP3 at 44.1 kHz
and 3.34 s for the 3 s WAV at 48 kHz. Use the low-rate fixtures for a
real-time check at that CPU speed. These emulator measurements establish
neither the acoustic level of a physical speaker nor silicon stability
above the rated clock.

## Handset speaker results

On the owner's S66 (hwid 333, cable RAM boot at 26 MHz) the generic
`read_bytes()` I²C read of PMIC register 00 failed on every attempt,
so the speaker never switched on and playback failed with -EIO. The S66
polling transfer `s66_transfer()`, which the backlight already used,
works. The speaker path now uses it for the ID read, the eight route
writes and the readback
([emulator gap](../emu-gaps/2026-12-13-s66-i2c-generic-read.md)).

With a weak battery the phone switched off silently within about a
second of the speaker route starting. Polled
traces showed the CPU clock switch completing and then everything,
timer interrupt included, stopping at once. That points to power loss,
not a hang. With a better battery five plays ran with every DSP command
acknowledged, 50–52 refill interrupts per second, 50=83 on and 50=B9
off, no write errors, and normal power-off. Use a well-charged, healthy
cell for speaker tests.

## The microphone

The stock's voice recorder. Addresses S66 v34 (Ghidra; the program's code equals the clean dump there), P:
and D: mask ROM 0602 (the bsp's listing `rom/dsp/0602.txt`). "Traced" is the stock S66 v34 in the emulator,
My MEdia → Audio → Options → Record Audio, with DSP, PMIC, SCU, CGU and GPIO traced.

1. **The mask ROM records no PCM.** The dispatcher of command 19 (P:1B22, P:5A2A–5A66) tests 0003, 0300, 0400,
   0040, 0602 and 0501: the PCM recorder (0010) and the frame copy (000C) of mask ROM 0801 aren't there. The
   stock records AMR: bit 8 encodes, bit 9 decodes, bits 12–14 are the AMR mode. The encoder takes 160 samples
   at D:2A48 (P:5C02), 8 kHz. What else there is stands under "FW89's PCM recorder".
2. **Order** (traced): the I2S pins 31–34; the script's "on" (`audio_routing_set_active_source`); command 19,
   seven words `0100 7FFF 0 0 0 0 0`, on the output pipe (`voice_memo_start_capture` A12860DC); at the end command
   19 with the one word 0 (`voice_memo_finish_capture` A1285FB0), then the script's "off". There is no wait
   between them: the start comes while the PMIC's writes are still in the queue. The DSP runs on the PLL
   (CGU_CON2 2000E172), as for playback.
3. **The mode** is `m100` for AMR mode m, 0 to 7 (`SndRec_Amr_SetCodecMode` A1286668); the S66 records in mode 0,
   4.75 kbit/s. `SndRec_Amr_SetInfo` A128626C adds 8000 when its caller asks. The last six words are what the script stored (DSetVmPar).
4. **A frame** is ready when COM flag 14 (4000) is set: the DSP writes 17 words to D:D8D7 (shared word D7,
   F60011AE), unless the flag is still set, when the frame is dropped (P:5D5B–5D6A). It then raises interrupt line 3
   (P:5D97; SCU F44000DC). Traced: the first 22 ms after the start, then every 20 ms.
5. **Taking it.** The interrupt (`dsp_interrupt3_lisr` A1044E9C) acknowledges with 4000 and wakes the handler
   `voice_memo_consume_capture_frame` A1286408: nothing if the flag isn't set; the frame's type is bits 3–6 of the
   first word; its bytes go into the .amr file as they are; then COM_CLR 4000. The stock has no time-out for a
   frame that doesn't come.
6. The functions that Ghidra calls `SndRec_Pcm_*` (A0BE2BD0–A0BE32F0) send mode 0200 and write frames to
   F60011D0 with flag 13: they are the AMR player.
7. **The route** is the script's with AudioMode VM_Only, UL_Source IntMic, VoiceMemo RecAmr, MicMute MuteOff; the trace has
   exactly the simulated commands and writes. What differs between the phones is
   [sgold-board-facts.md](sgold-board-facts.md) fact 38.
8. **The microphone's supply** (`PASIC_SetVoltage` A1006D40, supply 12) is bit 4 of PMIC 07 or bit 6 of 4D by the
   identification (fact 39 there). 07 also has the light's step-up; the stock keeps one shadow for both.

**Other stocks.** The start function's first 40 bytes are the same in all 15 clean dumps (S65 v58 A11A7FF0, CX65
v50 A119B26C, C65 v56 A11AAAC0, C75 v24 A08F0E64, CX75 v25 A096B02C, SK65 v50 A0A13CDC and so on); start, stop
and frame code of the CX75 v25 decompile to the same.

**FW89** (`platform/dsp/sgold_mic.c`, `hal_sgold_microphone()`) sends the same in the same order.
`test/emu/sgold_mic.py` compares its commands and writes with the phone's own script. Meant differences:

- PCM from FW89's own routine instead of the AMR encoder, at 16 or 8 kHz (next section).
- Where that gives nothing, the stock's AMR recorder in mode 7 (12.2 kbit/s), the best of the eight modes the
  stock's code knows, instead of 0.
- The PMIC's writes are done before command 25 and the start; the stock's are still under way.
- After 16 kHz the stop also sets 59 back to 00: the scripts' first write of 59 keeps the bits that are there.
- The reset has commands 28 and 2A as the S66's on every phone; the CX65, CX70 and M65 leave both out, the
  C65, C72, S65, SK65, SL65 and SP65 the 28.
- The light's supply bits in 07 are read from the PMIC instead of a shadow. A transfer that fails is tried
  three times, where the stock restarts the phone.
- No frame for 2 s ends the recording with an error, what was recorded stays; the stock waits for ever.
- A filter of FW89's own on the C65, C72, C6V, SL65 and SK65, within 1 dB of the stock's.
- The DSP runs the S66's patch stream on every phone (below).

A recording leaves `microphone on ok=… id=… bias=… 48=… 4a=… 4b=… 59=…` (read back) and
`microphone: PCM 16000 Hz, N frames, … late, … lost` in the log.

## FW89's PCM recorder

A recording is to be as good as on SGOLD2 (D206), so it needs the converter's samples. Addresses are mask ROM
0602's; the streams' are in the next section.

**What the ROM and the stocks have:**

1. The uplink frame, 160 samples, is at D:2908 after the sound chain (fact 7's records), then scaled by
   D:F562 to D:2A48 (P:594A–595C). It is made whenever the active mode D:5D93 or the pending one D:5D94 isn't 0
   or a call runs (P:5938–5942), whatever the mode's bits.
2. **Mode 0040** (P:5A89, coder P:8639, state D:3A93–3A97) records IMA ADPCM of D:2908: 45 words to D:D8D7, COM flag
   12, interrupt line 3. It is the only other recorder. No stock was found to use it, and it loses quality.
3. Voice recognition gets features, not samples: command 46 (P:AD3F) compares patterns in the DSP. The routing
   scripts end with an error for its AudioMode, VoiceRec.
4. The PMIC's converter is on the DSP's line I2S2. The chip has no such line for the ARM or its DMA.
5. **16 kHz.** The converter's rate is bits 0–3 of PMIC 59 (0: 8, 3: 16 kHz), the line's are words 5 and 7 of
   command 25 (1010: 8, 1020: 16 kHz). The stock's 16 kHz player uses this pair for the other direction: 59 = 30
   with 1020. The routing scripts have a selector for a wide-band microphone (SMVoice VB16), but a call with it ends
   the script with an error (S66: exit codes A5D3 and B5D3), and the recorder's branch doesn't look at it. Every microphone
   request of the scripts of 15 models has 59 = 00 and 1010: no stock runs the microphone at 16 kHz.

So there is no way to the samples without code of FW89's own in the DSP.

**The routine** (`dsp/recorder/recorder.asm`, 46 words):

- Nearly every function of the ROM first calls what its word in the table D:584D–58EC points at. The
  dispatcher's is D:5888, called with case 0 once a frame (P:5A2A); the ROM keeps nothing in a register over it.
- **The streams have a patch on this hook** (S66 P:01F6, C6V 01F2, the 8000 bytes 0203, the 8202 bytes 0207). Its case 0
  (S66 P:063B) fills the uplink frame D:2A48 and the downlink's D:2AE8 with zeros when a mode starts or ends, so
  that neither clicks. FW89's routine calls it first, at the address that the hook had, and the hook gets that address
  back after the recorder's stop. If that fails, the routine that stays only passes the call on.
- FW89 starts the recorder with mode 0010, a bit the ROM doesn't look at. The routine copies D:2A48 to one of
  three places in turn in the PCM player's buffer (D:DA2F–DC0E, behind a counter at DA2D and the next place at
  DA2E), sets COM flag 14 and raises interrupt line 3, as the AMR recorder does.
  Nothing plays while the phone records, so the buffer is free. Three places give the interrupt 20 ms at 16 kHz.
- **Layer 1 runs beside it.** Its shared words end at D:DA19 (word 219, the packet channel's eight uplink flags,
  [gsm-l1-sgold.md](gsm-l1-sgold.md)), below the buffer, and it loads no code. Its IDLE command would stop the
  recorder's mode as it stops a sound, so it is left out while the phone records.
- **Its place is P:0F00.** The streams load P:0000–0D94 (8000 bytes), 0000–0DED (8202 bytes) and 0000–0FFF (S66, C6V),
  the last with nothing but `nop` in 0D5F–0FDF and 0D3D–0FDF; all have the hooks' branches at 0FE0–0FFF. The ROM
  branches below 1000 only through those.
- For each recording the hook is read (command 21), the routine loaded with command 22 (P:1BB7), read back with 23 and
  compared, then hooked with command 20. A hook that points outside the streams' code is left alone: no PCM then.
- At 16 kHz the frames come every 10 ms. The chain's filter is for 8 kHz: FW89 converts its two sections by the bilinear
  transform, which leaves the sound up to 1 kHz as it was (within 0.4 dB on every phone from 200 Hz) and stretches the upper
  end from 3.4 to about 5.7 kHz. The gate's times are half as long.

**When it doesn't work** the recording goes on, and the log says why:

| Log | Then |
|---|---|
| `microphone: FW89's recorder isn't in the DSP, …` and `s66 PCM recorder …, recording AMR` | the DSP refused the code or the hook was taken: the mask ROM's AMR recorder, decoded |
| `s66 no PCM frame in … ms, recording AMR` | the same after 400 ms without a frame |
| `s66 microphone at … Hz` | how fast the samples come. Under 12 kHz the line stayed at 8: the samples are taken as 8 kHz and resampled, so the speed is right |

**The file** says 16 kHz, 16 bit, mono in each of these cases, since the samples are brought to that rate. On the
phone's own drive its two length fields stay FFFFFFFF ("to the end of the file"): FW89 rewrites nothing there. So a
recording that a hang, an empty battery or a pulled battery cuts opens and plays up to the last save, every 3 s.

**Is it really 16 kHz?** The system log ([logs.md](../logs.md), release and builds) of one recording with
some "s" sounds tells:

| Line | 16 kHz is real | Still 8 kHz |
|---|---|---|
| `microphone on … 59=…` | 03: the PMIC took the rate | another value |
| `audio: s66 microphone at … Hz` | about 16000 | about 8000: the line didn't follow |
| `audio: s66 microphone above 4 kHz … dB, steps A:B` | A and B near 50, and more than about -30 dB | 0:100 or 100:0: each sample comes twice. Near 50, but far below -40 dB: the converter filters at 4 kHz |
| `microphone: PCM 16000 Hz, …` | frames about 10000 µs apart | about 20000 |

**Tested in the emulator**, which runs the DSP's real ROM, streams and this routine: `test/emu/sgold_mic.py` on the
S66, C65, CX75 and C6V, one phone for each stream, `test/emu/sgold_recorder.py`.

**Not proven on a phone:** that the converter runs at 16 kHz with the microphone (taken from the stock's player, fact 5),
and the load of a frame every 10 ms on the DSP. FW89 knows mask ROM 0602 only; the CX75's stock has a stream for
a 0605 too.

## The DSP's clock

S66 v34, from the code and from a trace of the stock's start and idle screen in the emulator (109 stops in 56 s).
The same code is in all 16 stocks (`tools/re/locate.py`).

| # | Fact | Where |
|---|---|---|
| 1 | Each command function ends in `dsp_log_command_and_idle` A10C0F22: with no bit of the users' word (mask FEFE), no hold and the DSP not stopped yet, it stops the DSP at once. There is no waiting time | A10C0F22 |
| 2 | **The stop** (`dsp_request_stop_and_wait` A127231A): the last command's flag clear, 000E (IDLE) in shared word 5, COM_SET 1, SCU_DSP_INT 1 then 0, then CGU_STAT (F45000B0) bit 9 awaited clear, for at most 600 ticks, else the phone restarts through its fatal error. 0.2 ms in the emulator. The answer to IDLE isn't read | A127231A |
| 3 | Then `clock_client_set(client, 0)`: CGU_CON2 bits 28–29 from 2 to 1, in a second write bits 0–2 from 2 to 7 (2000E172, 1000E172, 1000E177), and CGU_OSC written with the value it has | A082D9C0, A082DBB8 |
| 4 | **The wake** (`dsp_clock_wake` A1272378, `clock_client_set(client, 6)`), before the flag of the next command: bits 28–29 to 2, then bits 0–2 to 2, the same CGU_OSC write. The command's flag is set 2 µs later, without a wait; its words may already lie in the shared memory | A10C0DB6, A1272378 |
| 5 | The PLL stays on. The display, the flash and the CPU divider's switches run the same in both states | trace |
| 6 | **Between paging blocks** the camped phone's DSP stands still too: its clock ran 9.5 ms of every 471 ms, 14.1 ms when the neighbours were measured (62 blocks in 25 s). In the frame interrupt before the block's first burst: CCH_RX's words, the clock on, the flag. After the block, in one interrupt: BB_OFF, IDLE, 0.2 ms, the clock off | trace, S66 v34 on the emulator's cell |

FW89 does the same (`platform/dsp/sgold_dsp.c`): sound, MIDI, the microphone and a call's route hold the DSP
from their first command to their last, and the last release stops it. Layer 1 holds it as long as the radio is on
and says in every frame whether it rests (`dsp_l1_rest()`): then its hold doesn't count, and its next command
turns the clock on. A sound that ends while layer 1 rests stops the DSP with an IDLE in layer 1's pipe.

**Deliberate differences:**

- **A DSP that doesn't take IDLE** counts as hung and is reset at its next use, instead of a restart of the phone.
- **The limit is 1 ms.** A DSP that took IDLE but still runs then has its clock cut, with a warning.
- **After a paging block the clock stops a frame later,** 4.6 ms: the frame interrupt doesn't wait for the DSP to take
  IDLE.
- **The neighbours are measured after the block.** The stock measures them in the frames of the block's bursts and sends
  BB_OFF and IDLE when both are over. FW89's layer 1, on SGOLD2 too, measures them in the two frames after the block, when
  BB_OFF and IDLE have gone out. So the receiver and the clock run up to four frames longer at every other block.
- **CGU_OSC isn't written:** the value doesn't change.

Like the stock, FW89 reads none of the DSP's words or flags while its clock is off, and turns it on a frame ahead of
an access burst.
- **Charge-only mode** leaves the clock of the DSP, which isn't started there, as the start set it. What the stock
  does there wasn't traced; the charger feeds the phone.

Not proven on a phone: that a real DSP stops and wakes like this. The log says once `dsp: clock off after N us, IDLE 0`,
and warns with `cut while it ran` or `dsp: hung (IDLE)`; sound that fails after a pause would show in
`dsp: restarted after hang`.

## Restarting the DSP

A DSP that stops answering is reset and gets its stream again (`platform/dsp/sgold_dsp.c`); when it counts as
hung and who hears of it is shared with SGOLD2 (`platform/dsp/hang.c`,
[dsp-manager.md](../dsp-manager.md#hang-recovery)).

**What the stock does.** Addresses are S66 v34. `dsp_pulse_reset` and the routine behind it are the same,
instruction by instruction, in all 16 stocks (S65 v58 A13223BC, CX65 v50 A12493D4, CX70 v56 A124C6A4, M65 v58
A1249C84, C65 v56 A12373C4, C72 v22 A1246830, SL65 v53 A12FA6AC, SK65 v50 A09881A4, C75 v24 A0A21118, ME75 v22
A0A1F728, CF75 v23 A0A293D8, CX75 v25 A0AA2AD0, M75 v25 A0AA1C8C, SP65 A131D230 and C6V A138B200 in the dumps
at hand).

| Step | What | Where |
|---|---|---|
| 1 | The DSP's clock on (client 6 of the clock code) | `dsp_pulse_reset` A0C4A518 |
| 2 | SCU_RST_REQ (F4400018) bit 0 set, the other bits kept | the same |
| 3 | COM_STATUS (F6000024) bit 0 clear, waited for at most 30 STM ticks | `dsp_wait_com_status_idle` A12722B4 |
| 4 | SCU_RST_REQ bit 0 cleared | A0C4A518 |
| 5 | SCU_DSP_INT (F4400030) bits 0-2 cleared, step 3's wait again | `dsp_verify_mask_rom` A0C4A54C |
| 6 | The mask read from shared word 0, then the stream as at the start | A0C4A54C, A0C4A30C |

The stock uses it only for its service test of the ROM (`DspTestBfc_HandleVerifyRom` A14A3C30). In normal use
it never restarts a DSP: a command whose COM bit isn't cleared within 100 STM ticks (`dsp_wait_runtime_pipe0`
A127238C, `…1` A12723DE, `…2` A1272430), or a pipe word that isn't 0 (error codes 3 to 5), ends in
`ExitLog_HandleError`, which restarts the phone.

**Deliberate differences:**

- **The phone doesn't restart.** The DSP alone is reset by the stock's own steps, as FW89 does on SGOLD2 (D123),
  and what played goes on.
- **All COM flags and shared word 0 are cleared before step 2:** the stock never resets a DSP that still owes an
  answer. Without it step 3 would wait for a flag that a hung DSP never clears, and step 6 could read the old mask.
- **The wait of step 3 ends after 1 ms** without an error: step 6 decides.
- **A command counts as unanswered after 20 ms,** three in a row as a hang.

Not proven on a phone: that a real DSP which hangs comes back with this reset. The log tells: `dsp: hung (…)`,
`dsp: at the hang …`, then `dsp: restarted after hang (…) in N us`, or `dsp: restart after hang (…) failed`.

## The streams of the stocks

Each SGOLD stock loads one patch stream, found by its form (`tools/re/stock_dsp_stream.py`, whose `--check`
compares a dump with FW89's table) and compared record by record. The first record is P:0000, 100 words,
and all branch to 0020.

| Bytes | SHA-256 | Stocks and place |
|---|---|---|
| 9192 | 63b53f6e21d9… | S66 v34 A11A8886 |
| 8000 | 693f539c6bd9… | C65 v56 A130BFCC, CX65 v50 A13B2552, CX70 v56 A13240DC, M65 v58 A13B2A1E, S65 v58 A13E9C50, SK65 v50 A0B58F30, SL65 v53 A13BA75E, SP65 A13E2A58 |
| 8202 | 6f83d473ee65… | C72 v22 A1326650, C75 v24 A0C55030, CF75 v23 A0C5EF58, CX75 v25 A0D07080, M75 v25 A0D0533C, ME75 v22 A0C53600 |
| 9192 | fcda3e6aa12b… | C6V A1400F68; early versions of the S65, CX70, C65 and SL65 too |
| 8118 | d4fcf754dfc9… | CX75 v13 |

**FW89 gives each phone the first of these that its model's newest stock loads** (`R65_DSP_STREAM` in
`tools/boardgen/r65_stock.py`, board data `dsp_stream_sha256`). The build takes the S66's from `FW89_FULLFLASH_S66`
and the other three from any dumps it finds in `FW89_FULLFLASH_<PHONE>` (`tools/sgold/audio.py`): the C65, the
CX75 and the C6V serve all, as would any other phone of the row. They cost 25,394 bytes of flash and no RAM.
A stream that no dump has is a warning in the build's output; its phones get the S66's, and their log says so:
`stream 63b53f6e: the S66's, this image has none of this phone's stock`. A phone that has its own logs only
the first four bytes of the hash.

They hook the mask ROM through the same table at P:0FE0. All hooks that FW89's playback, MIDI and recorder
run through are the same code in every stream, only at other addresses. What differs, against the S66's:

| Place in the S66's | Streams | What it does |
|---|---|---|
| P:0D5F–0FDF | 8000, 8202, 8118 | Nothing: the S66's and C6V's are filled up with `nop` |
| Hooks 5875 and 5877 (ROM P:3EED–4108) | 8202; 8118 only 5875 | Stricter limits for a bad frame in the AMR decoder of a call's downlink |
| Hook 584E, case 3 (ROM P:1DB6) | 8202, 8118 | The start of a call's speech decoder leaves the received frame's buffer D:28A9–28F5 as it is; the others clear it |
| Hook 5895, the interrupt's entry | 8202, 8118 | Saves and restores the register MIXP around the interrupt; the others don't, which could spoil a calculation in progress |
| Stages 39 and 3B of the sound chain (P:03B9, 03ED) | 8000, 8202, 8118 | The fade-in that protects the ear when it rings ("ASP"): other time constants. FW89 doesn't send these records |
| P:09A5, behind hook 58D3's entry | 8000, 8202, 8118 | A correction that follows the network's clock may not become positive |
| Hook 58D3's measurement records (P:08EA–091E) | C6V | Fills them in another order |
| Hook 58D4 (P:0B80) | C6V | No protection from interrupts while the sound's clock is corrected |
| Hook 58DB (P:06EA) | 8202, 8118 | Clears 4 words instead of 5 at D:41EA; what they are for hasn't been read |

So a phone with the S66's stream sounds and records the same. The differences are in calls: on the C72, C75, CF75, CX75,
M75 and ME75 mostly in how an AMR call sounds in bad reception. That is read from the code;
no emulated call has shown it.

## Stock MIDI

The Cingular control under the emulator (siemens-s66, virtual SIM, GSM off,
`--trace-io DSP,PMIC,CGU,SCU --trace-time`) played the stock file
"Siemens mobile.mid" from My Media → Audio → Cosmos at 159.74 s (the
S66 v34 control did the same from Favorites → Options →
Ring Tones → More Tones → Startup Melody). The 0602 DSP synthesises MIDI
itself, as the 0801 does on SGOLD2 ([dsp-midi.md](dsp-midi.md)), with its
own bank and record format. Times are seconds of guest time, values
hexadecimal, addresses S66 v34 unless stated (headless Ghidra on the S66
and S65 projects, and the traces).

1. At 160.0259 A082DBB8 selects the DSP clock (CGU_CON2 1000E177 →
   2000E172, DSP_CLKSEL PLL). The speaker route is the PCM one
   (PMIC 5B/5C = 72, 5A = 03, 52 = 72, 4F = 03, 42 = 02, 50 = 83) except
   **59 = 60**: DAC rate 6, the 32 kHz family. The PCM path uses 30.
2. The mailbox set-up is the PCM sequence above with three differences,
   all from the route tables FW89 already bundles: command 2D
   `0280 51BD 0001 0 0 0 403A 7D00` (640-word blocks, 32,000 Hz; route
   A11A0496) instead of `0140 507D … 4035 3E80`; 2B selector 602C with the
   three words at A11A04AA instead of 6015's; 2B selector 612F with the ten
   words at A119FF50 (PCM: A119FF2A); and the clock words of command 25 from
   A119E96C (`… 1040 0659 1040 0659 …`, PCM A119E92E with 1020). The stock
   ran the set-up twice before the download.
3. **Bank download.** The request handler A0AB9D8C waits for shared word
   0x28D (F600151A) to read FFFF, writes the chunk's length there (the
   first with bit 15: 80FF) and up to 255 words from 0x28E (F600151C) on,
   A0ABA4AC, then sends command 33 without arguments, on whichever pipe is
   free (4 or 2; the reply is FFCD). One chunk per request interrupt
   (SCU_DSP_SRC1, F44000D4): 21 full chunks and one of 0x8A words, 0x1575
   words in all, at 160.0835–160.0862. The waves **are stored verbatim**:
   A0ABA394 points the download at A134DE38 with the count 0x1575
   (literals A0ABA5D4/A0ABA5D8); the words there are the downloaded ones.
   After the last chunk 0x28D reads FFFF again.
4. **Start.** The first frame goes out with COM flag 10, then command 25
   with the PCM clock words and word 3 = 3 on pipe 4 (the PCM start).
   A0AB9FBC starts the sequencer (A13B01A4) with the instrument table's RAM
   copy at A87269A4 (literal A0ABA204).
5. **Frames.** On each request A0AB9ADC writes four 64-word lanes (5 ms
   each) at F600151A, F600159A, F600161A and F600169A (shared words 0x28D,
   0x2CD, 0x30D, 0x34D) and sets DSP_COM_SET 0400 (A10C0B34), as on SGOLD2.
   An empty lane is **C4CC** (SGOLD2: B800); the stock writes only that
   word. The lanes come from a ring (A86C30EC, 3000 words) of (32-bit 5 ms
   slot, length, words) entries that the sequencer fills ahead.
6. **Stop.** A0ABA444 sends a voices-off frame five times (lane 0: 2000,
   0, 2004, 0, … 2098, 0, A0A0, 0 (literal A0ABA5DC); lanes 2 and 3 empty),
   then empty frames; A0ABA144/A0AB998C send command 25 with mode 0 and
   clear flag 10, then the PCM stop and idle.
7. While MIDI plays the idle routine (A14B78B0) waits at 52 MHz
   (CON2 1000F177, divider bits 1100) instead of 26 MHz: see
   [sgold-s66-clocks.md](sgold-s66-clocks.md).

### The bank

Two parts, identical in every SGOLD stock checked
(`tools/re/stock_midi_sgold.py --check`: 103 of 206 distinct dumps carry
it, every one the same, the S65, S66, SL65, SK65, CX65/CX70/CX75, C65,
C72, C75, CF75, M65, M75 and ME75 stocks among them):

- The **instrument table**, 0xD0E words (SHA-256 f00b6fc5…), only the ARM
  reads it: 0x600 index words, then 258 zones of 7 words. Word 6·p + s of
  the index (s = 0–5) is program p's zone slot; drum key k's is word
  0x300 + 6·k (keys 27–87). On the S66 v34 the table is in initialised data
  at A009BCEC, copied to A87269A4; on the others it directly precedes the
  waves (S65 sw58: A122151C).
- The **waves**, 0x1575 words (SHA-256 2abf5e2f…), downloaded at each
  start: S66 v34 A134DE38, S65 sw58 A1222F38. The SGOLD2 stocks' waves
  start with the same words but are another bank.

### The sequencer

A13AFE2C–A13B2A58 (S66 v34): A13B01A4 initialises 16 channels (CC7 100,
CC11 127, modulation FF, bend range 2, tempo 500,000 µs (A13B06E4), slot
5,000 µs (A13B06E8)); A13B2210/A13B2588 run the events; A13B0E38
channel messages; A13B1434 controllers; A13B1E68 meta events; A13B1A0C
and A13B1B88 SysEx (GM on, master volume, SP-MIDI). Records, each
sub-command word `op | voice << 2 | 1`, bit 15 on the last of a lane
(A13B215C):

| Record | Words | Function |
| --- | --- | --- |
| Key-on `14xx` | zone word 1 with the level (bits 12–8), fnum << 6 \| octave << 2, zone words 2–6 | A13B075C |
| Key-off `04xx` | – (none for drums) | A13B0D60 |
| Volume `24xx` | level << 8 \| zone word 1 bits 15–13 \| 1 | A13B1354 |
| Pitch `34xx` | fnum/octave with zone word 1 bits 5–4, zone words 2 and 7 bits, modulation | A13B05A8, A13B11E0 |
| Damp `44xx` | – | A13B2694 |

- A13B050C picks the melodic zone: six slots per program, the last an
  alternative above threshold 0x21. 40 voices (A86EC528 = 0x28);
  A13B09EC allocates, with exclusive drum pairs 28/29, 42/44/46, 71/72,
  73/74, 78/79, 80/81, 86/87. CC10 (pan) is ignored: the synth is mono.
- Pitch: fnum table A13EAB74 (345 … 690, the SGOLD2's), the octave in the
  key-on; a bend (A13B03A8) multiplies fnum by 2^(cents/1000) from the table
  A13EABA8 (round(1000 · 2^(r/1000))) and folds the octave until fnum is
  within the table. The level curve A13EB37A is the SGOLD2's.

FW89 drives this synth the same way. The build bundles the bank from the
S66 vendor resources or a supplied backup. `lib/midi` encodes the records (MIDI_BANK_0602).
`platform/dsp/sgold_midi.c` downloads and plays them
([audiod.md](../audiod.md#midi)). In the emulator FW89 played "Siemens
mobile.mid" with all 756 records of the stock's run, the same and in the
same order, each within one 5 ms slot of the stock's. With the stock's gain
(command 28 first word 4000) the two captures' levels differ by 0.07 dB, and
their energy in 0–250 Hz, 250–1000 Hz, 1–4, 4–8 and 8–24 kHz by under 0.1 dB.
With the PCM path's 612F words instead of item 2's the same records came out with
2–8 dB more or less in those bands.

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

### CX70

The CX70v56 stock (lg3 dump, `--device siemens-cx70`) drives the same route at its
start-up sound: 5B/5C = 72, 5A = 03, 59 = 30, 52 = 72, 4F = 03, 42 = 02, 50 = 8B at 3.979 s, and
50 = B9, 42 = 00, 52 = 00, 4F = 00 to switch it off. A key press clicks as on the S66 (44 = 79,
46 = 67, 42 = 08, 44 = 62). Its route tables are not the S66's bytes; FW89 plays it with the S66's.
WAV, MP3 and MIDI play in the emulator with the S66's spectrum; not heard on hardware.
