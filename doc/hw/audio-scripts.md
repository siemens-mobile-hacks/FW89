# Audio routing scripts (stock "add_interpreter")

The format and meaning of the script with which the stock firmware routes audio, how far a
simulation of it matches traces, and how FW89 runs it.

## Summary

The stock firmware does not hard-code its audio routing. Each phone's flash holds one **audio
routing script**: a table of 16-bit words, organised as a decision tree. A routing request (open,
close, another user, a user leaving, a volume change) starts at an entry node. Each node selects
one branch by the value of one of 15 **selectors** (format, device, accessory, volume step,
sample rate, channels, ...). A branch is a list of commands. A command either calls another node
or is executed: it writes a PMIC (D1094) audio register, sends a DSP runtime command, waits, or
talks to an external amplifier client. The interpreter and the executor are the same code on the
EL71, S75 and S68. Only the scripts differ.

Simulated with [tools/audio_scripts.py](../../tools/audio_scripts.py), the script reproduces, write
for write, every stock sequence FW89 has traced (facts 40 to 49). The exceptions are listed in
those facts. FW89 bundles the script from the vendor resources or a supplied backup and interprets it
([FW89](#fw89)).

Ghidra names below are from /es89/EL71 (EL71v45). Addresses are EL71v45 unless a row says
otherwise. Values are hex unless they have a unit.

## Bluetooth stereo route (offline script comparison)

The routing scripts at S75 0xA03F95E2 (script version 0x002D) and EL71
0xA081112E (0x0025) both have a PCM0 `PlayBTSBC` branch. This is an
interpreter result. A real stock Bluetooth stream has not been traced.
The optional [audioscript-tool](https://github.com/siemens-mobile-hacks/audioscript-tool)
CLI 0.0.2 round-tripped each extracted script byte for byte through both
assembly and C-like source. Keep extractions and listings in local scratch.

```sh
audioscript-tool run -f "$FW89_FULLFLASH_S75" open -s Format=PCM0 \
    -s Action=PlayBTSBC -s BT_Acc=HsetBTSt -s SMVoice=Freq44 \
    -s SampleChn=Stereo -s Volume=10
```

For this selection, the five DSP command 43 headers that differ from
`PlaySpk` with no BT accessory are 60D9, 61DA, 62DE, 63DF and 6486.
Their script word offsets are 30F4, 310A, 16C4, 16C8, 2746 on S75 and
2FB3, 2FC9, 1560, 1564, 2806 on EL71. They use the alternate jump-table
bank (facts 12–13). The name of the route alone does not identify which
processor encodes the frames or how a player obtains them.

### Dispatch in the 0801 firmware

The mask ROM listing at P:4760–4766 masks the header to seven bits
and reads the program address from D:519D plus this index. P:4767–476F
adds three for a negative count and calls the result. The table below
uses positive counts. Read with `fw89 dsp-mem read 51A3 1` and
`fw89 dsp-mem read 51F6 7` after headset setup on both emulated
phones. Checked against the EL71 patch listing, S75 program reads
at P:1923 and the mask ROM listing.

| Header | Table word | S75 entry | EL71 entry | Observed setup |
|---|---|---|---|---|
| 60D9 | D:51F6 | P:1924 | P:191F | Stores E495 and enters the common setup |
| 61DA | D:51F7 | P:1928 | P:1923 | Stores E49A and enters the same setup, which copies 18 parameters to D:ED54 |
| 62DE | D:51FB | P:0570 | P:0570 | Stores FCB9 and branches to P:FC80 |
| 63DF | D:51FC | P:FCA6 | P:FCA6 | The page read at startup copies 22 words from D:CB22 to the structure at r7 + 11 |
| 6486 | D:51A3 | P:0AD6 | P:0AD6 | Stores 0AE0 and branches to P:DB9F |

These are setup observations. The ROM page during the stock player's
callback is unverified. No frame retrieval interface was established
from these headers.

Across both scripts, entries open/volume/close, 44.1/48 kHz, mono/stereo
and volume steps 0/10/15, the 72 single-entry runs agreed with
`tools/audio_scripts.py` on 768 DSP commands after normalization.
Compare against `Sim.request(entry, prelude=False)` for word indices
10/14/11 hex. Apply the executor's form-dependent truncation or zero
padding to command 37 and clear word 2 of commands 45 and 49. Keep
the preliminary ASP pass in firmware. It affects S75 jump-table numbering.
The CLI output is useful for inspecting routes, but is not a ready-to-send
DSP command stream. The format has no operation for FW89's command 57,
per-frame sample processing or returning encoded data to the A2DP worker.

### Equalizer and decoder selection

Compared the ordered DSP commands from 40 single open requests with
audioscript-tool 0.0.2. Inputs were S75 and EL71, PlaySpk with no
accessory and PlayBTSBC with HsetBTSt, PCM0 stereo, Volume 10, Freq44
and Freq48, each with Bypass and EqSet1 through EqSet4. For each fixed
board, route and rate the commands for Bypass and EqSet1 were identical.
Sets 2, 3 and 4 were identical to one another and omitted two records.
See selector 13 (fact 23), script word 30D6 on S75 and 2F95 on EL71.
The stereo parameter records at 30F4/310A and 314B/3161 on S75, or
2FB3/2FC9 and 300A/3020 on EL71, feed the common setup above.
This comparison does not establish a mapping for arbitrary EQ gains.

With PlayBTSBC, stereo, Freq44, Volume 10 and bypass, the PCM0, AMR,
ADPCM0 and VIDEO open requests emitted 19, 10, 18 and 8 DSP commands
respectively on S75 and 16, 5, 15 and 5 on EL71. ADPCM0 adds DUser14
(command 50) at script word 1C62 and 1BA3 respectively. These are route
setups. They do not establish a compressed input buffer or decoded output
contract. The Format selector (facts 23–24) has no MP3, AAC or FLAC case.
FW89 keeps its decoders and five adjustable EQ filters. A script can
select settings but cannot execute the per-sample biquad arithmetic.

## Traces used

Made with `tools/emu/emu.py start <name> --device siemens-<board> --flash <fullflash>
--trace-io DSP,PMIC --trace-time`. They are not committed.
- **T-EL71-BOOT, T-S75-BOOT, T-S68-BOOT:** boot to the idle screen with the switch-on melody
  (EL71v45, S75v40, S68v52).
- **T-CALL:** the stock EL71 (number 1000) calls the stock S75 (1001) on the Osmocom network
  (`tools/gsmnet/gsmnet.py start --cells 2 --codecs fr`, both phones with `--gsm trxmux`).
  It covers the dial, the S75 ringing, `ATA` on the S75, 10 s of call and `ATH` on the EL71.
- **T-S75-HS:** the stock S75v40 plays a 120 s 44.1 kHz mono WAV from the card in the Media
  player on the loudspeaker; about 6 s in, `mon qom-set /machine/peripheral/IO_CONNECTOR
  accessory headset-stereo`; then volume down 3, up 6 and down 16 (`kp_subtract`, `kp_add`).
  `--trace-io DSP,PMIC,GPIO --gsm off`.
- The traces of [dsp-audio-el71.md](dsp-audio-el71.md) and [dsp-audio-s75.md](dsp-audio-s75.md)
  through their facts.

`tools/audio_scripts.py check FULLFLASH --trace-log T --from S --to S --entry on,off --sel ...`
compares a simulation with a trace window. It compares the DSP commands and the PMIC writes as
two separate ordered streams (fact 33).

## Facts

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | **Where.** One script per firmware, in flash: EL71v45 at A081112E (0x3836 words); S75v40 at A03F95E2 (15143 words); S75v47 at A03F8CF2 (15248); S68v52 at A03BD822 (14867); the FW89 S68 test image at A03BC952. Words are little-endian u16. Other versions and models: [firmware-versions.md](firmware-versions.md). | el71, s75, s68 | `audio_scripts.py info`; Ghidra /es89/EL71 | verified |
| 2 | **Table.** The firmware finds the script through a table in initialised data: u32 count = 1, then per script {u16 length in words, u16 pad, u32 pointer}. EL71v45: file offset 12E28F8, copied to RAM A8F59138 (pointer at A8F5913C). Only the first entry is looked at. | el71 (s75, s68: same shape, found by the pointer) | Ghidra /es89/EL71 audio_routing_select_script A0510B80 | from stock code |
| 3 | **Header** (word index): [0] script version (EL71 25, S75v40 2D, S75v47 2E, S68v52 1E); [1] hardware ID (EL71 28, S75 20, S68 24); [2] 2E on all; [3] 0801 (the DSP stream's build, [dsp-boot.md](dsp-boot.md)); [4..9] DSetScal set 0: default pair, minimum pair, maximum pair (2000/1000/3000 decimal on the EL71); [A..F] the same for set 1; [10..14] the entry positions (fact 22); [15..18] format 2, 22, 1, 4 (decimal; checked by the loader); [19] entry for message 1642 (0 = none in all four scripts); [1A] 0. The header is 1B words. | el71, s75, s68 | Ghidra A0510B80; header dumps | from stock code |
| 4 | **Selection.** A0510B80 takes the flash script whose hardware ID matches the phone. EELITE block 45 can override it with a script that has a higher version and the same format words (and a service-mode check). EELITE block 42 holds user DSetScal values (fact 15). Neither block exists in the four fullflashes checked, so the flash script is used. | el71 | Ghidra A0510B80, audio_routing_get_volume | from stock code |
| 5 | **Code.** The interpreter core (EL71 A0510B00–A05123BD) is byte-identical on EL71v45, S75v40 and S68v52, apart from branch offsets and literal pools; the rest of the range up to A0513150 (the selector fill and helpers) is not identical on the S75. The executor (A04B33E0) is identical on the EL71 and S68 and about 97.6% so on the S75 (firmware-versions.md facts 4 and 5); its opcode 31, 34 and 35 cases post the same messages on all three (fact 56). The name strings (commands, selectors, values) are identical. | el71, s75, s68 | byte comparison of the three images; `tools/fw_scan.py` | verified |
| 6 | **Node.** Word = selector << 9 \| branch count (low 6 bits). The branches follow, one after the other, numbered from 0. The selector's current value picks the branch. Selector 0 ("Indep") is always 0. A value at or above the branch count is a script error. | all | audio_routing_select_branch A0511F8A; audio_routing_interpret A051201E | from stock code |
| 7 | **Branch.** Header word = command count << 10 \| length in words including the header (low 10 bits). A branch with count 0 is one word. The commands follow the header. | all | A0511F8A | from stock code |
| 8 | **Command word** = opcode << 9 \| 80 if the args are packed \| 40 "absolute" \| arg count (low 6 bits). Unpacked: one word per arg. Packed: two byte args per word, the high byte first, (count + 1) / 2 words. The interpreter reads the args, then passes the opcode and the args to the executor. | all | audio_routing_interpret_commands A051137E; audio_routing_decode_args A05110E6 | from stock code |
| 9 | **Opcode 0 (NoCmd)** counts as one of the branch's commands. It takes no words and does nothing. | all | A051137E | from stock code |
| 10 | **Opcode 3F (CallSubC)** has one word, the target node. It pushes the return position and the branch's remaining command count (stack of 32 entries of 6 bytes), then runs the target node. When the target's branch is done, the caller's branch continues. A request ends when its entry node's branch is done and the stack is empty. | all | A051201E; audio_routing_call_stack_push/pop | from stock code |
| 11 | **Opcode 3E (CallFunT)**: word 1 is a template position T. Word T is the override mask for args 16–31 and T+1 the mask for args 0–15. T+2 is the command word to run, followed by the template's fixed args. A set mask bit takes that arg from the call site (the words after word 1, in order) instead of from the template. The packed flag comes from the call site's word. With packed args, each byte is chosen separately. | all | audio_routing_expand_template; audio_routing_get_override_positions | from stock code |
| 12 | **DConfJTab numbering (opcode 2B).** The first arg is the JTAB record header. If the command isn't absolute, the header gets counter[header >> 13] added, and that counter then grows by 100. The DSP command sent is 43 with word 0 = the arg count (the record's word count) and the header and args after it. Absolute: the header is used as is and word 0 is −count (e.g. FFFE). The JTabBank value (0 or 80, opcode 36) is added to every header. | all | A05110E6; executor A04B33E0 | from stock code; matched (facts 40–47) |
| 13 | **Opcode 33 (JTabReset)** clears counters 0–5 and sends 43 `0001 <arg>`. **Opcode 36 (JTabBank)**: arg 1 sets the bank to 80, arg 0 to 0. Neither reaches the executor otherwise. | all | A051137E | from stock code |
| 14 | **Request state.** Before each request, audio_routing_reset_state clears the call stack, counters 0–5, the bank and the absolute flag. | all | audio_routing_reset_state | from stock code |
| 15 | **DSetScal (opcode 29)** sends DSP 41 with a pair taken from set 0 (arg 0 = 0) or set 1. The pair comes from EELITE 42 if present, else from the header defaults (fact 3). The script's own args are not sent. | all | audio_routing_get_volume | from stock code; matched (41 `2000 2000`) |
| 16 | **ASP.** Opens and closes first call FUN_A06022A4 (not the volume change, entry 14). It dry-runs entry 14 with selector ASP = 2. The dry run decodes every command and executes none. It keeps opcode 37's arg in A8E0A80C. Decoding still advances the JTAB counters, and they are not reset before the real request. That is why the S75's media graph starts at 410C/4204 and not 400C/4104. Result: if the device byte (fact 24's device code, the fifth argument's byte 1) is 1, 2, 3, 7 or 8, ASP = 1. Otherwise, if opcode 37 gave 0 and the previous dry run's had not, ASP = 2. Otherwise ASP = 0. A8EA7CA8 holds "the last dry run gave 0" (0 at start); every dry run updates it, also when the device byte decides. An opcode 37 arg other than 0 or 1 is a fatal "ASPVal" error. In practice, the first speaker playback after boot gets ASP = 2 (T-S75-BOOT) and later ones get 0 (the T-CALL ringtone). | all | Ghidra FUN_A06022A4, audio_routing_evaluate_asp A0512244, audio_routing_get_asp_value | from stock code; matched (T-S75-BOOT, T-CALL) |
| 17 | **PMIC opcodes, gains.** 11 ASetAmpG(path, gain): path 0→reg 40 (written only when gain = 39; otherwise only remembered), 1→41, 2→44 low 6 bits, 3→45, 4→50 with bit 7, 5→50, 6→51 and bit 7 of 50 cleared, 7→53 with bit 7, 8→53, 9→54 with bit 7 and bit 7 of 53 cleared. | all | executor A04B33E0 | from stock code; matched |
| 18 | **PMIC opcodes, paths.** 12 ACtrlPPAm(path, on, source): paths A/B set the low/high nibble of 48, C/D of 4C, to 8, 9, A, B or C for source 0, 2, 4, 6 or 8. Off clears bit 3 (low nibble) or bit 7 (high nibble). Paths E/F write the source to 4A/4E. 13 ACckCtrl(level, mode, duration): 44 bits 7:6 = level; 46 = duration \| mode << 5. 14 ASwitMux(path, value): path 1→49, 2→4D (bit 6 kept), 3→57, 4→4F, 5→55 (masked to 3F on PMIC types below 2). | all | A04B33E0 | from stock code; matched (stop sequence, fact 41) |
| 19 | **PMIC opcodes, the rest.** 15 ASetAdcSR → 59 low nibble; 16 ASetDacSR → 59 high nibble; 17 AConModeS → 5A; 18 ASetMuxI → 56; 19 AMonoCtrl → 42; 1A AStCtrl → 43; 1B AAdcCtrl → 4B; 1C ADacCtrl → 52; 1E AI2S_RX_C → 5B; 1F AI2S_TX_C → 5C. 19 and 1A acquire or release a resource when bit 2 of the value changes (FUN_A04D50B8, FUN_A04D5114, FUN_A04D526C). 1D ASetVolt(supply, value) controls supplies 0–12 through registers 06, 07, 08, 09, 0A, 0B, 14 and 4D. All four scripts use only supply 12, which sets or clears bit 6 of 4D. | all | A04B33E0 | from stock code; matched (EL71); fact 46 for the S75 |
| 20 | **DSP opcodes.** Command (pipe, words): 22 → 25 (2, 7); 24 → 36 (1, 3); 25 DConf2S → 37 (1, 2 + 9/9/18/18/18/14/14/23 for form (arg 1 & F) = 0..7); 28 → 40 (1, 4); 29 → 41 (fact 15); 2A → 42 (1, 1); 2B → 43 (fact 12); 2C → 44 (1, 14); 2D → 45 (2, 4, word 2 forced 0); 2E → 50 (2, 2); 2F → 49 (2, 4, word 2 forced 0); 3A/3B/3C/3D → 52 `3/4/5/6, a, b` (AFE: VRX1, VRX2, VTX, RING). 21 and 23 only store 3 and 6 words for later use. Pipes as in [dsp-boot.md](dsp-boot.md) fact 10. | all | A04B33E0 | from stock code; matched |
| 21 | **Control opcodes.** 30 WaitMS(ms) starts a timer (messages 1644/1645) and suspends the request; it resumes on expiry. 31 ExtLSMic(on) posts message 1650 (arg 0) or 1651 (arg 1) to the routing task and suspends; the handler tells the external amplifier client, if one is registered, and resumes at once without waiting for an answer (facts 56–58). 32 Exit logs the fatal "Aps exit value". 34 ExtLS and 35 ExtMic send messages to the client; no script uses them. 36 and 37 do nothing in the executor (facts 13, 16). | all | A04B33E0; AudioRouting_MsgProc A04B4872 | from stock code |
| 22 | **Requests** (AudioRouting_MsgProc A04B4872): message 1641 runs entry [10] "on" (the first user; also acquires the I2S2 GPIO); 1640 runs [11] "off" (the last user leaves); 1655 [12] (another user joins); 1656 [13] (a user leaves, others remain); 1643 [14] (volume or MMI reconfiguration, AudioRouting_ReconfigureFromMMI A04B4F24); 1642 [19] and 1657 (word 1000) can't be used with these scripts. Open: FUN_A04B4CC6; close: FUN_A04B4E70. | el71 | Ghidra | from stock code |
| 23 | **Selectors** (byte n−1 of A8D864F5 is selector n; names from audio_routing_get_selector_name A0511688): 1 TestMode, 2 Action, 3 Format, 4 MMiOpt, 5 WiredAcc, 6 BT_Acc, 7 ASP, 8 PROV_ID, 9 Volume (step 0–15), 10 SMVoice (sample rate), 11 AudioMute, 12 AudioVis, 13 Equalizer, 14 3DAudio, 15 SampleChn. The value names are in `audio_scripts.py` (SELECTORS). ASP has only two names (ASP_ON, ASP_OFF); value 2 has no name. | all | A0511688; get_selector_value A0512350 | from stock code |
| 24 | **Selector fill** (FUN_A0512E44). The audio type sets Format: 1 → PCM0/PCM1, 2 → ADPCM0/1, 3 → AMR/VIDEO, 4/5/6/8 → SSE160/161, 7 → SRT…, 10 → VRTrain, 11 → Call, 14 → 13. The device sets Action: 0 PlaySpk, 1 PlayWired (and WiredAcc from the accessory), 2 BTSCO, 3 PlayBTSBC, 4 PlaySpWrd, 5/6 PlaySpkBT; 6–8 for recording. MMiOpt comes from the handsfree and alternative flags. The rate in Hz sets SMVoice: 8000 → 0, …, 48000 → 8. SampleChn takes the channel count, ASP comes from fact 16 and Volume from AudioPath_SetVolume. The emulator's `--accessory headset-stereo` gives WiredAcc = HsetSt. | el71 | Ghidra | from stock code; matched (facts 40–47) |
| 25 | **Size.** Nodes reachable from the entries: EL71v45 308, S75v40 380, S75v47 382, S68v52 313. Command use (S75v40): CallSubC 1005, DConfJTab 665, DSetVol 503, ASetAmpG 474, ACtrlPPAm 90, Exit 84, ASwitMux 77, … WaitMS 4 (25 ms ×3, 200 ms ×1), ExtLSMic 16. The EL71 script has no ExtLS, ExtMic, ACckCtrl or AI2S_TX_C, and its only WaitMS is 25 ms. It has one ExtLSMic, in a subroutine that every media "on" and "off" calls (fact 52). | el71, s75, s68 | `audio_scripts.py` statistics | verified |
| 26 | **PMIC writes are queued.** The PASIC layer writes the RAM shadow (A8D9E703 + register) at once and queues the I2C transfer in a 50-entry ring (pasic_i2c_transfer, A057D9xx). In a trace the PMIC writes therefore lag the DSP commands of the same request. The order within each stream is kept. For example, the EL71 media start runs 5B 5A 59 52 (4F 42 \| 55 43), 37, 40, gain, 42 in script order. | el71 | Ghidra; traces | from stock code; matched |
| 27 | Opcode 2D (DCONF_PCMA on pipe 2, word 2 = 0) is the only 45 the script sends. The 45 commands with the block length in word 2 (start) and the pipe-1 45 at stop come from the player. On the S68 the player sends one more 45 on pipe 2 with word 2 = 0 after "off" (T-S68-BOOT 10.431 s), so it looks like the script's. The later 40 write and the `FFF7` JTAB of [dsp-audio-el71.md](dsp-audio-el71.md) fact 35 come from the SRT tone player (srt_play_note A06E638A, srt_apply_route_gain A06E6C84), not the script. | el71, s68 | traces; Ghidra | inference (EL71 SRT); verified (rest) |

### The bit 2 vote, the amplifier client and the players' own commands

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 51 | **The bit 2 vote** (opcodes 19 and 1A, fact 19). PASIC_MonoControl A04FCBF4 and PASIC_StereoControl write MONO_CONTROL (42) or STEREO_CONTROL (43) through the I2C queue. When the new value sets bit 2 and neither register has it, they first configure two CAPCOM PWM channels, `pwm_configure(h, 0x32, 0)` for both handles (A8D9E714 and A8D9E718, allocated in pasic_init A04FA504 as FUN_A04D5000(0x101) and FUN_A04D5000(0x5000102)), start the first (FUN_A04D5114) and set A8D9E7B8 = 1. pasic_i2c_completion A057D6E0 stops and frees both (FUN_A04D51A4, FUN_A04D50DC) once the write that leaves bit 2 clear in both registers has gone out, and clears A8D9E7B8. (A third path in PASIC_MonoControl stops the first channel through FUN_A04D526C under a condition the decompiler shows as A8D9E7B8 == 4, which nothing sets; not modelled.) So the "resource" is a pair of the SGOLD2's PWM outputs, held while bit 2 of 42 or 43 is set: CAPCOM1's timer and its compare channel 5 on PM_RINGIN, at a silent rest period (fact 63). **Media playback does not set bit 2.** The scripts set 42 = 04 or 43 bit 2 only in the call and handset scenarios (EL71: 32 AMonoCtrl 04 commands; the media and MIDI branches write 42 = 02/01 and 43 = 01/21/22). The stock's boot leaves 42 = 04 (tools/audio_scripts.py BOOT_SHADOW). | el71 (s75, s68: same executor, fact 5) | Ghidra /es89/EL71 PASIC_MonoControl, pwm_configure, pasic_i2c_completion, pasic_init; `audio_scripts.py dis` value counts | from stock code |
| 52 | **The external amplifier client (opcode 31 ExtLSMic, fact 21).** Every media request of FW89's scenarios reaches one: "on" sends ExtLSMic 1 at its end and "off" ExtLSMic 0 first, on all three phones (EL71 one command in the script, S68 one, S75 fifteen, `audio_scripts.py dis`). The client is an accessory with its own amplifier, a car kit or the Mobile Music Set, never the phone's own hardware (facts 56–59). With no such accessory there is no client and the request goes on at once; FW89 does the same and logs it at debug level ("audio: external amplifier op 31 N (no client)"). | el71, s75, s68 | `audio_scripts.py dis`; facts 56–59 | from stock code; verified (emulated, fact 59) |
| 53 | **The players' own DCONF_PCMA at stop.** The PCM player's stop starts with `len D6DB 0000 0400` on pipe 2 ([dsp-audio-el71.md](dsp-audio-el71.md) fact 11). The melody player's (the switch-on melody) is `0140 4CAD 0000 03E9` on **pipe 1** (stock EL71v45 boot, 8.0926 s). Fact 27's "pipe-1 45 at stop" is the melody player's. The PCM player's looks exactly like the script's own 45, so `audio_scripts.py check` keeps it; test/emu/audio_route_test.py expects it before "off". FW89's synth (midi.c) sends none at stop. | el71 | stock boot trace (`--trace-io DSP,PMIC`); dsp-audio-el71.md fact 11 | verified (emulated) |
| 54 | **The S75's call-end 4D (fact 49) is still open.** FW89's media scenarios never reach ASetVolt (on all three phones every 4D write of PCM and MIDI on the loudspeaker and the headset, all rates, steps 1, 10, 16, is ASwitMux's 00), so the difference affects call routing only. The S75 v40 program in Ghidra has no function at `PASIC_SetVoltage` (A01F0F38, [pmic.md](pmic.md) fact 31), so its callers couldn't be listed; that is the next step. On types 0 (revision 9 or 15) and 1 (revision below 3) supply 12 is SUPPLY_ENABLE_2 bit 4 instead (pmic.md fact 31); FW89's interpreter writes 4D bit 6 like the oracle's default, which is right for the owner's types 2 and 3. | s75 | `audio_scripts.py sim` sweep; Ghidra | open |
| 63 | **What bit 2's PWM pair is** (Ghidra project fid-EL71, program /EL71). The two handles pasic_init allocates are FUN_A04D5000(0x101) and FUN_A04D5000(0x5000102) (A04FA504). FUN_A04D5000 takes a resource by its arguments: 0x101 is "___TIMER___" of CAPCOM unit 1, 0x5000102 is PWM channel 5 + 8 of unit 1, "_PM_RINGIN_" (A04D4F88): CAPCOM1 CC5, the pin the bsp gives as PM_RINGIN (RF_STR1, GPIO 57, output ALT2; board-el71.md's pin table). The vote's FUN_A04D50B8 is pwm_configure(handle, 0x32, 0) (A04D4624): capcom_pwm_set_period with 50 Hz (A054D844) and capcom_pwm_set_duty(handle, 0, 0) (A054D9A0), so the line stays low; then capcom_pwm_start_timer(pwm, 1) (A054D5C0, FUN_A04D5114). How the timer's count comes from a frequency: [srt.md](srt.md) fact 22. When the vote ends, pasic_i2c_completion stops both (capcom_pwm_stop_timer A054D6C8, FUN_A04D51A4) and frees them (FUN_A04D46F4, FUN_a04d50dc). | el71 | the functions named; DAT_a054d814 from EL71v45 at file offset 0x54D814 | from stock code |

### The S75 headset and the external amplifier client

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 55 | **The stock S75 headset curve is the script's** (fact 50). The stock S75v40 recognises the emulator's `headset-stereo` (the headset icon shows) and moves the playing WAV to it: "off", then "on" with Format PCM0, Action PlayWired, WiredAcc HsetSt, SMVoice Freq44, Volume 11, ASP 1 (the device rule, fact 16): **17/17 DSP, 8/8 PMIC match**, ending in 53 = A0. Each volume key is one e14 request, DSP 40 then 53: **22 of 22 traced requests match the simulation**, Volume 0 to 14 (53 = B9, B3, B2, B0, AE, AC, AA, A8, A6, A4, A2, A0, 9E, 9C, 9A; Volume 15, 98, is above the player's top step). FW89's step 12 (Volume 11) is A0 on the stock too. Each key press also writes the key click (42 = 08, 44 = 62) before the request; the first press re-ran "off" and "on" (Volume 10) after a click (44, 46, 42), the later ones only e14. | s75 | T-S75-HS 64.1957–64.1970 s, 77–122 s; `audio_scripts.py check` | verified (emulated) |
| 56 | **Opcode 31 in the executor:** arg 0 posts message 1650, arg 1 posts 1651 to the routing task's own queue, any other arg does nothing; the request suspends (the executor returns 1). Opcode 34 posts 164D/164C (arg 0/1), 35 posts 164F/164E, without suspending. | el71, s75 | EL71 audio_routing_execute_command A04B33E0 (case 31); S75v40 executor A01AE854 (cases at A01AEC1E, A01AEC32, A01AEC4C, base literal 164D at A01AEE64) | from stock code |
| 57 | **The client** is registered through the accessory manager ("WAS"): the routing task subscribes with mask 40003 (message 1648 → FUN_A04CA96C(40003, 1646)); when an accessory device whose descriptor flag word overlaps the mask becomes active, the manager posts 1646 `{0, device id}` (FUN_A0542E64). The routing task keeps the id (EL71 A8D86470, S75 A8D0591C) and opens the device with mode 2 and reply message 1647 (FUN_A04CAA60 → FUN_A0543C2C, which calls the descriptor's open callback with the new handle; handle +4 = the mode). The handle (EL71 A8D86480, S75 A8D0592C) is 0 when the open fails. Device descriptors: u8 id, u32 flags at +4, open callback at +8, message callback at +C. | el71, s75 | EL71 FUN_A04B50B8, FUN_A04CAA60, FUN_A0543C2C (A0543D0C–A0543D14), FUN_A0542E64, FUN_A05432C0; S75v40 FUN at A01ABCD0 (mode 2 at A01ABCEA, reply 1647) | from stock code |
| 58 | **Only accessories with their own amplifier accept mode 2.** Open callbacks: headsets (EL71 ids 14 mono, 15 stereo, A061FE0C; S75 12, 13, A02B3F0C and A032AA98; S68 14, 15, A028C718), the EL71 music cable (A062047C) and the car kits "easy" and "portable" (EL71 04, 03, A06EFBCC; S75 03, 04, A03273D0) accept only modes 0 and 4 and return 2 otherwise. Mode 2 is accepted by the car kits EL71 06 "CkAtcLinefit" (A06EEB10), S75 01, 02, 06–0A (A0324E44, A03260C8, A0327D50), S68 06 (A031285C), and by the Mobile Music Set (S68 id 1F, flags 40083, A028CF98; S75 id 1D, A041D820, open A02B46EC). With a client, 1650/1651 send it a code (EL71/S68 34 off, 35 on; S75 32 off, 33 on) only when its own state flags allow (EL71 A8D86484/88, set by its replies 'F'–'I' on 1647), and resume the request right after posting. The Mobile Music Set (EL71/S68 type 1F, S75 type 1D) gets 36 (S75 34) on "on" and, on "off", a 325 ms timer (message 1658) instead. The linefit car kit forwards the codes to its controller as message 1B3A (FUN_A06EEC98); nothing in this path writes a GPIO, the PMIC or the W2182. | el71, s75, s68 | EL71 FUN_A04B4FDE, FUN_A04B5020, FUN_A04B5060, FUN_A04B5108, FUN_A06EEC98, acc_device_handler_create; S75v40 A01ABBF6, A01ABC38, A01ABC78, A01ABD34; descriptor scan of EL71v45, S75v40, S68v52 | from stock code |
| 59 | **With a headset, the stock has no client.** In T-S75-HS, after the plug, the S75's routing state reads type 13 (the stereo headset's id), reply queue FFFF and handle 0 (`xp` at A8D0591C), i.e. it was notified and its mode-2 open was refused. During the whole playback (speaker start, plug, the headset's off and on, 22 volume requests) the only GPIO writes are the I2S2 pins at the start (fact 22), the accessory lines at the plug, PM_RF2_EN and the watchdog; none near the ExtLSMic points, and the requests go on at once. | s75 | T-S75-HS (`--trace-io DSP,PMIC,GPIO`, 57.7–122 s); monitor `xp /16wx 0xA8D0591C` | verified (emulated) |

### FW89

FW89 runs the script itself: `platform/audio/route_script.c` is the interpreter and executor,
written from this page, and `platform/dsp/routing.c` makes the requests
([audiod.md](../audiod.md#routing)). The script reaches the phone inside the image, bundled from the
base at build time (entry type 4 of the image's index, `tools/embedded_audio.py`), where it is
accepted only by SHA-256 over its length (boards' `[audio]`: EL71 v12, v22, v31, v41, v45; S75 v31,
v32, v35, v40, v42, v47, v52; S68 v31, v38, v47, v52; E71 v45;
[firmware-versions.md](firmware-versions.md)),
the hashes being the detected board's (its descriptor), so one image serves the S75 and S68.

- Selectors (fact 24 for a media player): Format PCM0 (the PCM player), SSE160 (the synth), Call
  (Freq08; the earpiece, the loudspeaker or a headset and the mute, facts 48, 49, 60, 64, 66 and
  67) or AMR with Action Record (the microphone, fact 62) or RecordWrd (a headset's, fact 68; the graph is
  the recorder's own on the EL71 and S68);
  Action PlaySpk or PlayWired with WiredAcc HsetSt or HsetMono (fact 65; the music cable is played
  to as a stereo headset, whose volume works); Volume =
  FW89 step - 1; SMVoice from the rate (the player uses 16 to 48 kHz); SampleChn from the channels
  (the synth: stereo on the EL71 and E71, mono on the S75 and S68, [dsp-midi.md](dsp-midi.md)
  fact 6). The device code for
  the ASP rule (fact 16) is the Action's: 0 for the loudspeaker, 1 for the headset (ASP 1).
- The PMIC shadow starts as the stock boot leaves it (`audio_scripts.py` BOOT_SHADOW); writes go
  through `hal_pmic_script_write()`, which keeps SWITCH_MUX_5's per-type mask (pmic.md fact 33).
- Waits: open and close sleep; a volume request suspends at its wait (the S75 loudspeaker's
  200 ms) and the player's next block resumes it.
- PMIC writes are synchronous, where the stock queues them (fact 26): the order within each stream
  is the stock's, the order between PMIC and DSP can differ by a few hundred microseconds. No trace
  shows a dependency on it, which isn't proof.
- ExtLSMic: no client, the request goes on at once, as on the stock without a car kit or Mobile
  Music Set (facts 52, 56–59; FW89 routes stereo to the S75 set without a separate
  amplifier client, [accessory.md](accessory.md#s75-mobile-music-set-ims-700)). The bit 2 vote: CAPCOM1 CC5 on
  PM_RINGIN started at its rest period and stopped again (`hal/ringin.h`, facts 51, 63).
- The gain per step that audiod's dB curve uses comes from an e14 request run without side
  effects (the last write to 50 or 53).

Emulator acceptance (test/emu/audio_route_test.py): PCM on the loudspeaker at 32,
44.1 and 48 kHz in mono and stereo, volume steps up, down and to the mute step, the stop, MIDI
(the SSE160 request the switch-on melody also makes) and the EL71 headset: every traced PMIC
audio write and DSP command matches the simulation on el71, s75 and s68. The same for a call's
routes, moves, levels and mute in test/emu/call_route_test.py.

The S75's headset curve (fact 55) is quieter than the EL71's, by 7 codes (10.5 dB) at the starting
step 12. It is what the stock S75 does with a stereo headset in the emulator; untested by ear.

### SGOLD

The SGOLD stocks (DSP mask 0602) have a script too, with the same words and commands; other are the header
and the selectors. `audio_scripts.py` finds and simulates it like the SGOLD2 ones, and
[sgold-board-facts.md](sgold-board-facts.md) facts 34-37 come from it. FW89 interprets it for a call ("A
call on SGOLD" below); the players and the recorder send the S66's loudspeaker and microphone routes from
their own code.

- **Header.** [0] version, [1] mobile type (`audio_routing_init` S65 v58 A128872C compares it with
  `hwid_get_mobile_type`), [3] 0602, [4..F] the two DSetScal
  sets, [10] on, [11] off, [12] volume, [13] 3, [14] 21 or 1C, [15] 3, [16] A or 5. The S66 and C6V stocks
  have an older one: a word shorter at the start ([1] type, [2] 0602, [3..E], [F] on, [10] off,
  [11..14] 3, 1A, 3, 8) and no volume entry: a volume change there runs the last node that chose by VolSpeech
  or VolPlayer again. The CX65, CX70 and M65 images hold two scripts, for type 0 and their own, with the
  same loudspeaker steps.
- **Selectors.** 21: WiredAcc, BT_Acc, ClipAcc, MMiOpt, DL_Dest, DL_PCM0_S, UL_Source, AudioMode, VoiceMemo,
  AnalogS, MicMute, Slider, TestMode, VolSpeech, VolPlayer, SMVoice, SMPCM0, ChnVoice, ChnPCM0, ASP, PROV_ID.
  The player and the ringer: DL_Dest Speaker, AudioMode Ringing.
- **Where.** S66 A119D7D0, S65 A130EA36, SP65 A1309582, CX65 A1201FA6 and A1204C72, CX70 A122BE72 and
  A122EB3E, M65 A1201BF2 and A12048BE, C65 A121C962, C6V A12F582E, C72 A12284A6, SL65 A1209752, C75
  A09F460E, ME75 A09F2F82, CF75 A09FABDE, CX75 A0A658C6, M75 A0A60BD2, SK65 A0B41FF2 (the dumps of
  sgold-board-facts.md).

### A call on SGOLD

Addresses are S65 v58's. The code behind a call's sound (`tools/re/sgold_call_functions.txt`: the script's
interpreter, the selectors, the DSP command senders and the PMIC setters, 58 functions) was compared in all
16 phones' stocks with `tools/re/sgold_l1_compare.py --list`:

| Stocks | Against S65 v58 |
|---|---|
| SP65, CX65 v50, CX70 v56, M65 v58, C65 v56, SK65 v50, SL65 v53 | the same code (one to six small helpers aren't found, of selectors that a call doesn't use) |
| C72 v22, C75 v24, CF75 v23, ME75 v22 | same senders and PMIC setters; the interpreter is compiled in other pieces |
| CX75 v13 and v25, M75 v25 | the same; command 39 is one more that does nothing |
| S66 v34, C6V | same senders and PMIC setters; the older header and no volume entry |

What the traces below show is therefore the script, which each phone has its own of.

- **Which script.** The one of the phone's mobile type. EELITE block 0x45 replaces it when its version is
  higher and its words 13, 15 and 16 are 3, 3 and A (A128872C); none of the dumps has that block, and
  FW89 doesn't look for it. Types: CX65, M65 and CX70 share 0, 4 and 5 (their images hold two), CX75 1, M75 2,
  SP65 3, S65 and S66 6, C65 and C6V 7, C75 9, CF75 10, SL65 11, ME75 13, C72 14, SK65 15.
- **Selectors** (`audio_routing_selectors_build` A128AC2C): DL_Dest 1 (Speaker), UL_Source 1 (the
  microphone), AudioMode 1 (Call), MMiOpt 0 for the earpiece or 2 (StdHdsfre) for the loudspeaker, MicMute 1
  with the microphone on or 0 when it is muted, VolSpeech the level. The volume's mode 5 (rising) is step 1
  (`audio_routing_set_volume_selectors` A128AFFC).
- **Requests**, in the order S66 v34 makes them in a call: answered, loudspeaker on or off and
  mute on or off are each one "on" with the new selectors, with **no "off" before it**; another volume is the
  volume entry, on the S66 and C6V the last node that chose by VolSpeech; the end is "off".
- **Volume** has steps 0 to 4, and 0 is silent (gain B9), so a call has four levels. The PMIC's gain (50) of
  steps 1 to 4:

  | Phones | Earpiece | Loudspeaker |
  |---|---|---|
  | S65, S66, SP65, C75, ME75 | 9D 9A 97 94 | 8D 8A 87 84 |
  | CX65, CX70, M65 | 9C 99 96 93 | as the S65 |
  | C65, C72, C6V | 9B 97 95 93 | 8E 8C 8A 88 |
  | SL65, SK65 | 91 91 8E 8E | 89 87 85 82 |
  | CX75, M75 | 9D 9B 98 95 | 8B 88 85 82 |
  | CF75 | A0 9D 9A 97 | as the S65 |

  The volume keys of the S66 don't go below 1. The step a call starts with is the user's: 4 in the S65's,
  S66's and ME75's dumps, 2 in the C65's, C75's, CF75's, CX65's, CX75's, SK65's and SL65's.
- **DSP commands.** Script command 2D is DSP command 45 with **eight words on pipe 1**
  (`dsp_control_pcm_player` A13423CE), where the SGOLD2 has four on pipe 2. 25 is command 37 with 9, 9, 18 or 3
  coefficients by its form (A1342214). 2E, 2F and 3A to 3D end in an error (`audio_routing_execute_command`
  A124A450). After each command the stock waits, with a limit, until the DSP has read it
  (`dsp_wait_runtime_pipe1`).
- **PMIC.** Command 1D's channel 6 (the microphone's supply) is bit 4 of register 07 on the older PMIC and
  bit 6 of 4D on the newer ([sgold-board-facts.md](sgold-board-facts.md) fact 38).
- **Command 43 with length FFF7** during a call isn't the script's: `srt_play_note` (A11AC838) sends a tone's
  resonator.

**Checked with traces.** `tools/re/sgold_call_trace.py FULLFLASH TRACE` finds a call's requests in an emulator
trace of a stock or of FW89 and compares every DSP command, word for word and in order, and every PMIC write
with that phone's script. Left out of the PMIC's are the key click (42, 53, 54 around it), the other bits of 07
(the light's), and 48's source while its amplifier is off; command 41's calibration words are compared apart. An
answered call matches on S65 v58, S66 v34, C65 v56, CF75 v23, CX65 v50, CX75 v25, C75 v24, ME75 v22, SK65 v50
and SL65 v53, each on the Osmocom network; loudspeaker on the S66; levels, mute and end on the S65, S66, C65,
CF75 and ME75; levels on the SK65. The stocks of the C6V, C72, CX70, M65, M75 and SP65 haven't been traced in a
call: for them the script itself, read from their dumps, is the proof.

**FW89.** `tools/sgold/routes.py` takes from the user's own dumps, at build time, the branches that a call and the
headset use of each phone's script, 1394 to 1739 words a phone; nothing of them is in the repository.
`platform/audio/route_script.c` runs them (`platform/dsp/sgold_call.c`). Every request of every phone gives the
same commands in C as in `audio_scripts.py` (`test/host/tools/test_sgold_routes.py`). A phone whose dump the
build doesn't have gets the script of the nearest phone (`LIKE` in `routes.py`), the build warns, and the log says
`ANOTHER phone, not this one's`. Differences from the stock, all deliberate:

- A new call starts at level 3, between the stocks' 2 and 4; the level is then the user's.
- A PMIC write that fails three times gives up the route and switches everything off; the stock restarts the phone.
- A recording ends when the call connects, before the route opens. Its stop sets the converter back
  from 16 kHz (59 = 00), and all 16 scripts write 59 = 00 and the I2S line's words 1010 (8 kHz) in a call's "on".
  The route switches the microphone itself and doesn't use `hal_sgold_microphone()`.
- With a headset in, a call is on the earpiece.

**The headset.** `platform/dsp/sgold_headset.c` makes the script's requests for a song, the synth, a volume
change and the headset's microphone; the facts and what FW89 decides itself are in
[sgold-board-facts.md](sgold-board-facts.md#the-headset). `sgold_call_trace.py --headset` finds them in a trace,
the stocks' start melodies (S66 v34, C65 v56, CX75 v25) and FW89's sound alike.

### Oracle

`tools/audio_scripts.py` stays the reference: its `Sim` is what the C interpreter is cross-tested
against (test/host/tools/test_route_script.py: synthetic scripts always, about 600 scenario
sequences per phone with a fullflash) and what test/emu/audio_route_test.py compares traces with
(`Sim.request()` per request on one `Sim` per session, `read_trace()`, `compare()`). The ASP rule
is the caller's: `Sim.request()` keeps the ASP selector it is given, so a caller that wants the
stock's rule runs the dry run itself (audio_route_test.py `Oracle.request`). Keep `Sim`'s fields
and these functions' signatures, or change both tests with them.

### Cross-check against the traced sequences

Each row is a simulation compared with a trace by `audio_scripts.py check` or with a fact's records.
Selectors not listed are 0.

| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 40 | EL71 44.1 kHz mono loudspeaker start (Format PCM0, SMVoice Freq44, Volume 10): the 13 records of [dsp-audio-el71.md](dsp-audio-el71.md) fact 40, facts 3, 6 and 12, 40 `…000A`, 50 = 88: **match**. | el71 | dsp-audio-el71.md | verified (simulated vs traced) |
| 41 | EL71 graphs of facts 43, 44, 45, 46 and 34/48 (headset mono at 32, 44.1 and 48 kHz; headset stereo at 32, 44.1 and 48 kHz, WiredAcc HsetSt), fact 49 (52 = 70, 43 = 01), the stop (facts 11 and 13, including the second 4D from ASetVolt 12): **match**. | el71 | dsp-audio-el71.md | verified (simulated vs traced) |
| 42 | EL71 volume steps 1–15, loudspeaker: gain 98, 96, 94, 92, 90, 8E, 8C, 8A, 88, 87, 86, 85, 84, 83, 82; headset: AD, AB, …, 91 (2 apart). Both match facts 38/39 and the EL71 rows of [pmic-stock-writes.md](pmic-stock-writes.md). A volume change is entry 14: DSP 40 and the gain register only. | el71 | simulation; dsp-audio-el71.md | verified |
| 43 | EL71 rate sweep: matches facts 2, 5, 7, 42 and 46. Not traced: stereo below 32 kHz uses block length 140 (dsp-audio-el71.md fact 2 says 640 for all stereo). | el71 | simulation | simulated |
| 44 | T-EL71-BOOT switch-on melody (on, off; Format ADPCM0, SMVoice Freq16, Volume 8): **33 of 33 DSP commands and 27 of 27 PMIC writes match**. | el71 | T-EL71-BOOT 3.3–8.1 s | verified (emulated) |
| 45 | S75 44.1 kHz mono and stereo starts at 32, 44.1 and 48 kHz ([dsp-audio-s75.md](dsp-audio-s75.md) facts 13, 17, 18): all 19 or 27 JTAB records **match** (ASP 0: not the first playback after boot, fact 16). The 200 ms WaitMS explains the "about 0.2 s later" of fact 2. Volume steps 1–15: loudspeaker A3, A1, …, 87 (2 apart; matches the S75 row of [pmic-stock-writes.md](pmic-stock-writes.md)) and `FFFE 4018 xxxx` per step. | s75 | dsp-audio-s75.md; simulation | verified (simulated vs traced) |
| 46 | T-S75-BOOT melody (ADPCM0, Freq16, Volume 15, ASP 2): **39/39 DSP, 30/30 PMIC match**. | s75 | T-S75-BOOT 4.7–6.8 s | verified (emulated) |
| 47 | T-S68-BOOT melody (PCM0, SMVoice Freq22, Volume 8): **35/35 DSP, 27/27 PMIC match**, plus the player's 45 of fact 27. | s68 | T-S68-BOOT 6.0–10.5 s | verified (emulated) |
| 48 | T-CALL, EL71 (caller, handset): the stop of the dialling tone and the call start (off, on; Format Call, SMVoice Freq08, Volume 8) **match: 50/50 DSP, 20/20 PMIC**. The call start writes no PMIC register. It sends AFE profile 37 `0060 8004 …`, 40 `4000 1C85 0010 0009` and 52 `0003 00FF 0180`. Call end (off): 14/14 DSP, 20/20 audio PMIC writes **match**; PMIC 0C and 13 are written in the same window by something else. | el71 | T-CALL 34.2495–34.26 s, 44.49–44.53 s | verified (emulated) |
| 49 | T-CALL, S75 (callee). Ringtone start (on; Format SSE160, SMVoice Freq32, Volume 15, ASP 0): **24/24 DSP, 9/9 PMIC match**, including the 200 ms WaitMS before 42, 50 = 83 and `FFFE 4018 0333`. Answer (off, on; Format Call, Freq08, Volume 12): **47/47 DSP, 26/26 PMIC match**. Call end (off): 14/14 DSP match, PMIC 20 of 21: **the last 4D write is 40 in the trace and 00 in the simulation** (ASetVolt 12 off, fact 19). | s75 | T-CALL 28.74–28.9443 s, 33.1625–33.2 s, 43.68–44 s | verified (emulated); the 4D difference is open |
| 50 | Gains the scripts give for PCM0 44.1 kHz, Volume 1–15 (not traced unless a row above says so): S75 loudspeaker A3…87; S68 loudspeaker A0, 9E, …, 84; EL71 and S68 headset AD…91. **The S75 headset (HsetSt and HsetMono, register 53) is B3, B2, B0, AE, …, 98**, so the gain field runs 33, 32, 30, …, 18. The stock S75 writes the script's values (fact 55). | el71, s75, s68 | simulation; T-S75-HS (S75 headset) | simulated; S75 headset verified (emulated) |
| 60 | S75v40 handset, a short incoming call. The stock call path starts when answering and unwinds about 100 ms later. Comparing on and off together with Format Call (1), SMVoice Freq08 (0), Volume 12, other selectors zero, gives 47/47 DSP commands and 26/26 PMIC writes. PMIC 4D = 40 at 30.10633 s and 30.20704 s, then 00 at 30.20725 s. This instance agrees with the script. The longer call in fact 49 remains unexplained. | s75 | Stock EL71v45 calling S75v40, local trxmux, two FR cells, DSP/PMIC trace 30.1054–30.208 s, `tools/audio_scripts.py check` | verified (emulated) |
| 61 | DSP command words at F6001042 (pipe 1) and F600107A (pipe 2), signalled at F600001C. S75v40 writes pipe 1 IDs 25, 28, 29, 2A, 2B and 2C (hex) at PCs A09A3062, A09A3154, A09A319E, A09A31C4, A09A322A and A09A3262. Pipe 2 IDs 19, 2D, 31 and 32 at A09A3440. | s75 | Fact 60, DSP writes by PC | verified (emulated) |
| 62 | EL71 stock sound recorder start (Format AMR, Action Record, SMVoice Freq08, Volume Step1): **all 11 records match** — 41 `2000 2000`, 44 `0004 0000 0004 0000 00A0 00A0 00A0 0960 0000 0000 0006 0000 0006 0000`, 43 `0001 0000`, 43 `0002 0164 0001`, 43 `0005 2011 0080 7F80 1000 7FFF`, 43 `0003 405E FFFF 0005`, 44 `0004 003E 0004 8008 …`, AFE profile 37 `0060 8004 0000 0023 4000 0042 1C30 0…` (20 words), 37 `0000 4000 0…` (11 words), 40 `4000 3000 0006 0002`, 42 `0000`. Volume Step0 gives 40 `0000 4000 0006 0001`, Step2 `4000 1C97 0006 0003`. The recording itself is VM_CMD 25 ([dsp-audio-el71.md](dsp-audio-el71.md) fact 56). FW89 requests this route at Freq16 and sets the converter's 16 kHz bits in profile 37's word 3, which the script leaves at 8 kHz for the built-in microphone (there, facts 61 and 63). | el71 | trace 47.806733–47.807040 s, `tools/audio_scripts.py trace` and `sim` | verified (simulated vs traced) |
| 64 | **The call volume.** The stock keeps a voice volume level of 0 to 5 (SoundAE_ClampVoiceVolumeLevel A0595EEC). Two functions turn a level into the script's Volume selector, both with the same values: SoundAE_VolumeTranslationToObs A0595CC4 and AuMa_SetVolumeFromLevel A058EAD8 give 0, 1, 4, 8, 12, 15 for the levels 0 to 5. SoundAE_VC_SetVolumeExt A05A5F48, called from Profile_VoiceCallVolumeCallback A05AD66A, applies it to the running call. Simulated e14 requests (Format Call, Action 0, SMVoice Freq08) have five different results in all: Volumes 1–3, 4–6, 7–9, 10–12 and 13–15, on the scripts of the EL71 v45, the E71 v45 and the S75 v40, so each level is a loudness of its own. Level 3 is the Volume 8 of fact 48 and level 4 the Volume 12 of facts 49 and 60. | el71 (code), e71 and s75 (script only) | Ghidra /EL71; simulated requests | verified for the EL71; for the E71 and S75 the level table itself was not read |
| 65 | **The mono headset and the music cable have routes of their own** ([accessory.md](accessory.md) fact 13). Format PCM0, Action PlayWired, stereo, 44.1 kHz, Volume 11: the stereo headset gets 55 = 0C, 43 = 01, 53 = 99; the mono one 56 = 02, 55 = 11, 43 = 22 and 53 = A0, seven codes (10.5 dB) quieter at every step; on the S75 both have 53 = A0. The music cable (WiredAcc 19) has the stereo headset's 55 and 43 with one gain for all steps, 53 = 91, the stereo headset's step 15; the S75's script writes no gain for it. | el71, e71, s68, s75 | simulated requests | the mono headset's EL71 route matches FW89's trace |
| 66 | **A call's outputs.** Format Call, SMVoice Freq08. The earpiece is Action 0 with MMiOpt 0, the loudspeaker Action 0 with MMiOpt 2 (StdHdsfre), a headset Action PlayWired with WiredAcc HsetSt or HsetMono. MMiOpt 1 and 3 (the alternative microphone) give routes without a complete graph on all four phones, and so does the music cable (WiredAcc 19: 8 events), which has no microphone. The mono and stereo headsets' call routes are equal except on the S75 (43 = 22 and 21). The S68's three routes are complete. **Gains at the five levels** (fact 64): loudspeaker, register 50: EL71 89 86 83 83 80, E71 8E 8B 88 85 82, S68 90 8D 8A 87 84, S75 8E 8B 88 85 82; headset, register 53: 9E 9A 96 92 8E on all; earpiece: on the EL71 and S68 only the DSP's volume (40, 52), E71 50 = 9D 9B 98 95 92, S75 50 = A0 9E 9B 99 97. The E71 and S75 set the earpiece and the loudspeaker with the same register, 19 to 30 dB apart. | el71, e71, s68, s75 | simulated requests; selectors: `audio_routing_selectors_build` A0512E44 (EL71) | EL71, S75 and S68: test/emu/call_route_test.py |
| 67 | **Mute and a change of the output are off, then on.** AudioMute Uplink (1) leaves only DSP command 42 = 0 out of "on"; "off" always sends 42 = 1, so the microphone stays off until an "on" without it. The stock compares the old and the new parameters (`AddControlMon_AudioParamsDiffer` A04B0F12, `AddControlMon_FormatNodeDiff` A04B0FA4): the handsfree mode (+30h, `SoundAE_VC_HandsFreeMode` A05A5DE8), the mute (+8, `SoundAE_VC_MicMute` A05A5C8C) and the accessory are structural, `AddControl_HandleReconfigure` A04B1BE8 stops the routing and starts it; the volume alone is entry 14. | el71 | code; simulated requests | test/emu/call_route_test.py |
| 68 | **Recording from a headset** is Action RecordWrd (7) with WiredAcc HsetSt or HsetMono, device code 1 (`audio_routing_selectors_build` A0512E44). Both kinds get the same route on each phone, whole at 8 and 16 kHz; 53 is set (9E at Volume Step1), 50 is not. The music cable's route has no graph, no supply and no gain: it has no microphone. What the EL71's and S68's graph does to the sound: [dsp-audio-el71.md](dsp-audio-el71.md) fact 66. | el71, e71, s68, s75 | simulated requests | test/host/tools/test_route_select.py |
| 69 | **AudioMute at volume 0.** The stock sets AudioMute to Dwnlink (3) when the volume is 0 and the microphone isn't muted (`audio_routing_selectors_build` A0512E44: selector 11 from the parameters' +8 and +10h). It changes nothing: the script's only choice by AudioMute has the same commands for Dwnlink as for None. FW89 sends None. | el71, s75, s68 | decompile (EL71); the three scripts as listed and simulated by `audio_scripts.py`, "on" and entry 14 with formats Call and PCM1 at step 0 | verified (simulated) |

## Sequence

One request, as the stock runs it:
1. Fill the selectors (fact 24). For an open or close, run the ASP dry run first (fact 16).
2. Reset the request state (fact 14), but not the JTAB counters after an ASP dry run.
3. Start at header word 10–14 (fact 22). Select the branch, run its commands in order, and follow
   CallSubC and CallFunT (facts 6–13).
4. The executor writes PMIC registers through the queue (fact 26) and sends DSP commands
   synchronously. On WaitMS or ExtLSMic the request suspends until the timer or the client
   answers.

## Open questions

- Fact 49: why the S75 keeps 4D bit 6 set at the end of a call. The EL71 clears it, and so does
  the S75 at the end of the boot melody. The supply may have another user during the call
  teardown, or the S75's PASIC layer may handle supply 12 differently.
- Fact 16's device byte values 7 and 8 (recording kinds) weren't traced; the sound recorder's start
  is fact 62.
- Bluetooth, car kit, TTY, recording, video and the AMR/voice recorder scenarios were not traced,
  only simulated.
- What the stored words of opcodes 21 and 23 are used for.

### E71 v45

The stock BC85 v0300 bootcore at flash offset 0x3E000 identifies E71. The
firmware model at 0x8FC70 has vendor BENQ-SIEMENS at 0x8FC80. The bootcore
tag survives installation and distinguishes E71, EL71 and S68.

The E71 v45 dump scanned with `tools/fw_scan.py` and `fw89img` has the
EL71 mask 0801 startup stream at A0C77414 (14,742 bytes), the shared MIDI
bank at A086166C and the NTC table at A01E8CA4. The routing script at
A080A686 has its own hash, version 0x14, hardware ID 0x2D and 13,123 words.
The board file pins the stream and script hashes.

The host routing comparison with `FW89_FULLFLASH_E71` found a DConfJTab
with 25 data words at script word 0x16B0. Its additional count word brings
the parameter count to 26, within the 27-word DSP pipe. The C and Python
interpreters agreed on all 628 sequences, including the handset call
selectors (Format Call, Freq08, Volume 8). E71 starts at the EL71 volume
settings with its own routing script. Physical output levels and microphone
operation still need hardware testing.

### PCM processing and reuse

On S75v40, running the open script for PCM0, PlaySpk, stereo, no accessory,
volume 10 and EQ bypass selects the sample rate at script word 0x27AB.
Command 45 sets the PCM block size at 0x279B (16 kHz) or 0x27A6 (44.1 kHz).
The switch at 0x206B also changes the command 43 descriptors for both
channels, including slots 0x6209 and 0x630A at 0x214C and 0x2158 for
44.1 kHz. Repeating at 8, 16, 32, 44.1 and 48 kHz gives five different
parameter sets. The downstream chain includes the two channels and the
output stage (0x2197–0x21A7 at 44.1 kHz). This shows configuration of
the live PCM route. It does not establish an independent resampler or a
mixer with a second arbitrary PCM input and caller-owned output.

In the 0801 DSP ROM listing the middle of the three pages covering
P:E495 has entry points at P:E495 and P:E49A. P:E495–E49E selects
D:5C04 or D:5C10 and reads D:ED52 or D:ED53. P:E49E–E4C0 uses
D:ED60 and a coefficient pointer at D:ED54 for a multiply-accumulate
loop. The other pages do not have both entries at those boundaries.
The address alone therefore does not identify a callable filter. Its
state belongs to the active route. FW89 leaves that state alone and
uses its own direct-output filter, interpolation and software mixing.
