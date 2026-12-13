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
