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
