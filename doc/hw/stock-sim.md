# SIM card: what the stock firmware does with it

How the EL71v45 stock treats the PIN codes typed in the dialler, fixed dialling, the card's clock,
the files it reads at the start, the operator name and the SIM toolkit. All of it was read
statically in Ghidra; nothing here was traced or tried with a card. The electrical side, the ATR, the
PPS and the retries are in [sim.md](sim.md), the timers' clocks in [clocks.md](clocks.md).

**Read** = seen in the code or tables at the address; **inferred** = concluded from it. Addresses
are the EL71v45's. "sNN" is service NN of the SIM service table; "FDN" is fixed dialling.

## 1. PIN codes typed in the dialler

| # | Fact | Source | Basis |
|---|---|---|---|
| 1.1 | Four codes: 04 change PIN1, 042 change PIN2, 05 unblock PIN1, 052 unblock PIN2. **Only the `**` prefix** counts; `*`, `#`, `*#` and `##` with these numbers are malformed. | table A0C513A0; A09B63C4, A09B6824 | read |
| 1.2 | `**04*old*new*new#` and `**042*…`: each field 4–8 digits. `**05*PUK*new*new#` and `**052*…`: PUK exactly 8, new PIN 4–8. All three fields are needed, digits only, and the two new ones must be equal. | A0C513A0; A09B6408, A09B64C6 | read |
| 1.3 | Wrong length, a missing field or two different new PINs: "malformed". A fourth field, or anything else where the last `#` belongs: "not this code". | A09B64C6, A09B66C0 | read |
| 1.4 | **The code runs when the last `#` is typed** at the end of the text; Send isn't needed. It doesn't run while automatic redial is active or the screensaver is code protected. Send runs it too. Without the last `#` it is no code. | A066523C, A0665C22; tables A0C518EE, A0C51998, A0C518D0 | read |
| 1.5 | Malformed when `#` is typed: an error box, but only if the prefix is `**` and a further character that isn't `#` follows the code; otherwise nothing happens and the user can go on typing. | A066523C | read |
| 1.6 | Malformed on Send (a wrong prefix too): an error box, **nothing goes to the network**. | A0665C22, A09300FA | read |
| 1.7 | The "not this code" case on Send goes on to normal dialling, where a text ending in `#` is taken as USSD, so it would reach the network. | A09C1B46, A09B6994 | inferred |
| 1.8 | The PIN entry screens accept the codes as well when the typed text starts with `*`. | A0669272, A066A7BA | read |
| 1.9 | The same codes arriving by the other dial path (applications, AT) aren't run; result 9 is reported. | A093221C | read |
| 1.10 | Change PIN1 needs the PIN request to be **on**, else "not possible". Change PIN2 needs PIN2 to be initialised, and with no tries left it is "not possible" without a command. One request at a time. | A0588F96, A0588DDC; A0589588, A0589956, A058965A | read (the PIN2 bit's meaning: inferred) |
| 1.11 | **Unblock doesn't check that the PIN is blocked**: UNBLOCK is always sent, after a fixed 1 s delay. | A05891A8, A05896AA; delay table A080B8E8 | read |
| 1.12 | Commands (CLA A0, P1 00): VERIFY 20, CHANGE 24, DISABLE 26, ENABLE 28, UNBLOCK 2C. P2 is 01 for PIN1 and 02 for PIN2, but 00 for UNBLOCK of PIN1. PINs are padded with FF to 8 bytes. | A0CED6DA, A05883F8 | read |
| 1.13 | After every one of these commands, a failed one too, a STATUS refreshes the tries left. | A0CED78E, A0CEE060 | read |
| 1.14 | What is shown: a success popup or a failure popup. **No number of tries left** after a dialled code; only the PIN entry dialogs show it. | A04FE86C, A05BFE24, A0669FA2, A066A090, A0669DC6, A0669EB0; dialogs A05BFEE8 | read |
| 1.15 | A change that uses PIN1's last try: the SIM process sees 0 tries, reports 0x0D and goes to its state 10 (PUK during operation). A good UNBLOCK there returns to idle; with no PUK tries left it goes to state 14 (card switched off). The card isn't started again. | A0CCAB4E, A0CCAC98 | read |
| 1.16 | The PUK dialog follows from that report. | A04FE86C | inferred |
| 1.17 | PIN request off: DISABLE (26) with the typed PIN1, only with s1; on: ENABLE (28). Both are refused as "not possible" when s1 isn't active or no tries are left. If the wished state is already set, success is reported without a command. | A079453A, A05892B8, A0589372 | read |

**Not established:** the exact words of the popups (ids only, for example 0x2C4 for "not possible").

## 2. Fixed dialling

### When it is on, and the files

| # | Fact | Source | Basis |
|---|---|---|---|
| 2.1 | A service counts only when **allocated and activated**; bytes missing at the end count as 0. For a phase 1 card s3, s5 and everything from s13 on is dropped, so it never has FDN. If EF-SST can't be read, s2, s4 and s7 are assumed. | A0CEBF16, A0CEC0A8 | read |
| 2.2 | Without s3 FDN is off and the steps below are skipped. | A0CEBD8A | read |
| 2.3 | **EF-IMSI 6F07, then EF-LOCI 6F7E:** SELECT and GET RESPONSE; if bit 0 of the file status (byte 12, offset 11) is 0, REHABILITATE (A0 44 00 00 00). A failure is ignored. This is before the IMSI is read. | A0CEA590, A0CEA650 (steps 7, 8 of A0CEBD8A) | read |
| 2.4 | **EF-ADN 6F3A** decides, on phase 2 cards and later: file status bit 0 = 0 (invalidated) → **FDN on**; 1 → off. Bit 2 = readable and updatable while invalidated. | A0CED226, A0CECBF8 (step 9); flag A8EA4968 bit 4 | read |
| 2.5 | EF-FDN 6F3B, and EXT2 6F4B with s11, are only sized at the start; the address book reads the records later. | A0CEBD8A steps 10, 11; A099E1B4, A099E1FE, A099E22C | read |
| 2.6 | EF-BDN 6F4D (s31) is in the file table but in none of the start sequences: barred dialling isn't supported. | A0FED2DC, A0CEBD8A, A0CEB640 | read; "not supported" inferred |
| 2.7 | With FDN on and ADN not readable while invalidated, the SIM phone book is hidden. | A099C072, A099B842, A099DE88 | read |
| 2.8 | Switching FDN asks for PIN2 and needs s3, an initialised PIN2 and another status bit (A8EA4968 bit 5). On = INVALIDATE (04) of EF-ADN, off = REHABILITATE (44), after which IMSI and LOCI are checked again. | A0589794, A0589858, A0588296, A0CED17A | read |

### The comparison

| # | Fact | Source | Basis |
|---|---|---|---|
| 2.9 | **The stored number must be a prefix of the dialled one**, compared from the first digit. Digits may follow. | A099EFE8, A0A85892, A0A8575A, A0A85978, A09C9036 | read |
| 2.10 | Type of number: "international" matches only "international"; "unknown" and "national" match each other. `+` and `00` aren't converted. | as 2.9 | read |
| 2.11 | A stored BCD digit **D matches any one dialled digit**, but not a missing one. `*` (A), `#` (B) and C are compared as they are. | as 2.9 | read |
| 2.12 | An alphanumeric entry is compared as text, with `?` as the wild character. | as 2.9 | read |
| 2.13 | A stored entry without digits would match everything. | as 2.9 | inferred |

### What is checked

| # | Fact | Source | Basis |
|---|---|---|---|
| 2.14 | **Calls**: the check runs before SIM call control. Order of the call checks: 112 and emergency numbers first, FDN, then the names, then call control. | table A0C52968; A09C26D0, A09C276C, A09C205A, A09C20F0 | read |
| 2.15 | **Emergency numbers are exempt**: a match there cancels the FDN check. | A09C1E0A, A09C1E8A, A09C1EF8, A09300FA | read |
| 2.16 | **Fails closed**: not in the list, or no FDN storage → the call is refused. While the phone book is still loading, the call waits. | A09C2062, A09C20F0, A09C26D0 | read |
| 2.17 | The refusal reaches the application as a dial error of kind 4 (message 0x6002) and message 0x61A5; the dial error text is id 0x30E, or 0x2FF for sub-code 1. | A09C20F0, A05BED1A | read |
| 2.18 | **Supplementary service codes are checked too**: the request is rebuilt as `*SC*…#`, `*#SC#` or `#SC#` and looked up like a phone number. | A09C0F84, mask 0x20070 | read |
| 2.19 | **USSD is checked too**: the text (7-bit, 8-bit or UCS-2) is turned into a phone number and looked up. A text that can't be written in phone number digits is refused. | A09C11F2, mask 0x20040 | read |
| 2.20 | **An answer in an open USSD session isn't checked**: when the session is already the user's, the text is sent directly. | A066E796, A093709E, A09C8E3E, A09C8DB8 | read |
| 2.21 | `*#06#` and the PIN codes run in the phone before these checks, so they always work. | A09300FA, A092FDC6 | read |
| 2.22 | **SMS: only the destination** is looked up, with the same prefix rule. The service centre address is passed along but not compared. | A0EE0C0C, A0D7CA14, A0B65ECE, A0AAC36A | read |
| 2.23 | A long SMS is checked once, for its first part. Not in the list: nothing is sent and the sender gets status 2. | A0EE0C0C, A0EE0C74 | read |
| 2.24 | **A file that can't be read counts as one that isn't there.** Any status but 90, 91, 9E and 9F is a failure; the step ends as "skipped" and the next file's turn comes. Nothing is read again. | A0CEC936; A0CED226, A0CEAF90, A0CEBD8A, A0CEC0A8 | read |
| 2.25 | So fixed dialling stays **off, and calls are allowed**, when the phase (then phase 1), the service table (2.1) or the status of EF-ADN can't be read: only an answer with bit 0 clear sets the flag. | A0CEAE50, A0CEC0A8, A0CED226, A0CECBF8 | read; the flag clear at switch-on: inferred |
| 2.26 | With the flag set and EF-FDN unreadable everything is refused (2.16). | A0CEBD8A, A09C2062 | read |

**Not established:** how pauses and post-dial digits in the dialled number are treated; the words of
the two dial error texts; the text for a refused SMS; what A8EA4968 bit 5 stands for.

## 3. Clock stop

| # | Fact | Source | Basis |
|---|---|---|---|
| 3.1 | The condition is the **file characteristics byte (offset 13) of the STATUS answer** at the start, taken again after each PIN command. | A0CEAE50, A0CEE060; A8EA484D | read |
| 3.2 | Bit 2 set → the clock stops **high** (also for "only high", bit 0 clear). Else bit 0 or bit 3 set → **low**. Bits 0, 2 and 3 all clear → the clock never stops. | A0CCB02C, A0CEE060 | read |
| 3.3 | It stops **500 ms** after the last job, in the SIM process's idle state (11) or its PUK states (9, 10), with no message waiting. In the PIN entry state (8) it runs on. | A8E00A28 (set in A0CCA138), A0CCABE6, A0CCAE1C | read |
| 3.4 | **Stop:** SIM_CON bit 12 (0x1000) set for high, cleared for low; wait 900 µs; SIM_CON bit 10 (SIMON, 0x400) cleared; SIM_CLC bit 0 (DISR) set; the module's clock request released. | A0579D9C, A0807170; literal A0579F88 | read |
| 3.5 | **Restart:** clock request; SIM_CLC DISR cleared; SIM_CON SIMON set. | A0579BCC, A08071AC | read |
| 3.6 | **Every** command, not only the first after a restart, waits 255 µs before its first byte. | A0579944 | read |
| 3.7 | With the 1 MHz STM and the 3.25 MHz card clock that is about 2925 clocks before the stop and 829 after the restart, so the 1860 and 744 clocks of GSM 11.11 are both kept. | 3.4, 3.6, [clocks.md](clocks.md) fact 7 | inferred |
| 3.8 | **The stock polls the card by itself:** 27 s after the stop it restarts the clock, sends STATUS and stops again. A failed STATUS ends in the error state (15). Any request starts the clock at once. | A8E00A24 = 27000 ms (written only in A0CCA138), A0CCAF4E, A0CCADB2 | read |
| 3.9 | The same 27 s STATUS runs when the card doesn't allow the clock to stop. | A0CCB02C | read |
| 3.10 | The toolkit doesn't keep the clock running: only a waiting message does. A toolkit poll (6.9) is an ordinary request and restarts it. | A0CCB02C, A0CCAE1C, A0CED3E8 | read |
| 3.11 | The byte's bit 4 (3 V card) must be set, else the card isn't used (state 14). | A0CCA918, A0CEDB94 | read |

## 4. Files read at the start

A phase byte of 0 or 1 means phase 1, 2 phase 2, 3 or more phase 2+ (A0CEC57A, read). "Size" means
SELECT and GET RESPONSE only, for the record count; the records are read later. All of the table was
read in the code or in the file table A0FED2DC.

| # | Step | Files, in order | Source |
|---|---|---|---|
| 4.1 | Before the PIN | STATUS, 6FAE phase, 6FB7 emergency numbers, 2F05 and 6F05 languages, 2FE2 ICCID | A0CEAE50 |
| 4.2 | After the PIN | 6FAE again; phase 2+: **TERMINAL PROFILE**; 6F38 service table | A0CEC0A8 |
| 4.3 | Phase ≥ 2: locks and FDN | 6F2C (s33), 6F32 (s34), 6F3E (s15), 6F3F (s16), then the FDN steps (2.3–2.5) | A0CEBD8A |
| 4.4 | Identity | 6F78 access class, CPHS 6F16, 6F14, 6F18, then 6F07 IMSI, 6FAD, 6F7E LOCI, 6F20 Kc, 6F74 BCCH, 6F7B forbidden networks | A0CEBB3A |
| 4.5 | Phase ≥ 2: always | 6F31 | A0CEB640 |
| 4.6 | Phase ≥ 2: charges, groups | s5: 6F39, 6F37, 6F41. s14: 6F45. s18: 6F49 size. s25: 6F48. s30: 6F50. s35: 6F47 size | A0CEB640 |
| 4.7 | Phase ≥ 2: numbers | s13: 6F44 size. s4: 6F43. s10: 6F4A size. s6: 6F3D size. s12: 6F42 size. s19: 6F4C size | A0CEB640 |
| 4.8 | Phase ≥ 2: names | s17: 6F46 SPN. s51: 6FC5 size. s52: 6FC6 size. s17 with s56: 6FCD | A0CEB640 |
| 4.9 | Phase ≥ 2: GPRS, networks | s38: 6F52, 6F53. s43: 6F60. s44: 6F61. s45: 6F62 | A0CEB640 |
| 4.10 | Phase ≥ 2: mailbox, MMS | s53: 6FC7, 6FC9, 6FC8 sizes. s54: 6FCA. s55: 6FCB, 6FCC. s57: 6FD0, 6FCE. s57 with s59: 6FD2. s58: 6FCF | A0CEB640 |
| 4.11 | CPHS | 6F15 (CPHS service 1), 6F17 size (3), 6F12 size (2), 6F19 (5), 6F13 and 6F11 always | A0CEB470 |
| 4.12 | Last | 6F30 (s7), 6F3C size (s4), 6F40 size (s9) | A0CEB032 |

| # | Fact | Source | Basis |
|---|---|---|---|
| 4.13 | A card is a CPHS card when **6F16 can be read**. 6F14 (operator name) is then always read, 6F18 (short name) only with CPHS service 4. | A0CEBB3A | read |
| 4.14 | EF-IMSI unreadable → state 14, the card isn't used. Its length octet isn't checked. | A0CEBB3A, A0CE96EC | read |
| 4.15 | With s43 or s44, 6F30 isn't read. | A0CEB640, A0CEB032 | read |
| 4.16 | Kc and its sequence number are stored together, after the card's answer to RUN GSM ALGORITHM. | A0E36BAE | read |
| 4.17 | A failed read of EF-FPLMN isn't remembered: the next refused network is written with an empty list around it. | A0CEBB3A, A0CE830E, A0CE83B6, A0CE960E | read |

## 5. Operator name

One routine names any network (A08D31DA): the idle screen, the network list and AT+COPS all use it.
It takes the network and "full" or "short", and the first source that has a name wins.

| Order | Source | Condition | Where |
|---|---|---|---|
| 1 | EF-SPN 6F46 | only for hard-coded national roaming: home 214-04 on 214-01, home 262-13 or 262-14 on 262-03 (not for 262-13 when SPN's bit 0 is 1) | A08D319E, A093C3CC, A093D6B0 |
| 2 | A table of names in the phone's own data | empty in the EL71v45 flash | A08D3162, A8DA60D4 |
| 3 | **EF-SPN** | the home network, registered there, and SPN's **bit 0 = 0** | A0935BE0, A08D30F8 |
| 4 | **EF-PNN through EF-OPL**, by network and area | the network the phone is registered in | A093514E |
| 5 | EF-PNN through EF-OPL, by network only | any network | A09351BC |
| 6 | **Name sent by the network** (MM/GMM INFORMATION) | one of the last 4 names kept | A08D3738, A08D3538, A0F021BC |
| 7 | **CPHS 6F14**, then 6F18 (for "short" the other way round) | the home network, SPN not in use | A0935E7E, A0935ED8 |
| 8 | An operator name stored in the EEPROM | for exactly that network | A09353C0, A0935290 |
| 9 | **Built-in table**, 736 networks, name and country | exact match | A093533C, A09352F6 |
| 10 | "MCC MNC" text | nothing else found | A093552A |

| # | Fact | Source | Basis |
|---|---|---|---|
| 5.1 | The order above. | A08D31DA | read |
| 5.2 | SPN display condition: only **bit 0** is looked at. Bit 0 = 0 and registered at home → SPN **replaces** the network's name. Bit 0 = 1, **or not registered at home** → the network's name with SPN **below it on a second line** (not in the roaming cases of order 1, where SPN alone is shown). Bit 1 ("SPN not required") is ignored. | A0935BE0, A08D332C, A05C42B8 | read |
| 5.3 | An SPN whose first character is FF counts as no SPN. | A0935BE0 | read |
| 5.4 | "Home" is a comparison with the IMSI's network. The equivalent networks of 6FCD aren't used for it. | A0CE93E4, A0CE95F4 | read; 6FCD inferred |
| 5.5 | Idle screen: "full" name first; if it is longer than 18 characters the "short" one, cut to the width if that is still too long. Line breaks become spaces. | A05C55BC | read |
| 5.6 | Full or short missing in PNN or in the network's message: the other one is used. | A093510E, A08D31DA | read |
| 5.7 | At home with **no OPL records read**, PNN record 1 names the network. | A093514E | read |
| 5.8 | OPL: at most **64 records**, the first match wins. The area matches when lower ≤ LAC ≤ upper, both ends included. A LAC of FFFE (none) skips the area check. | A0934F70, A093559C | read |
| 5.9 | **PNN record number 0 in OPL = no PNN name**; the search goes on with the next source. Only PNN records 1–10 are used. | A093514E, A09351BC, A093510E | read |
| 5.10 | If no area matches (order 4), order 5 still takes the first OPL record of that network, whatever its area. | A08D31DA, A09351BC | read |
| 5.11 | OPL's network digits: **D matches any digit**. A missing third MNC digit (F) on either side matches; for MCC 31x with a first MNC digit below 7 a third digit 0 counts as missing. | A0934E6C | read |
| 5.12 | PNN coding: tag 43 full, 45 short; coding bits 4–6 = 0 → packed GSM 7-bit with the spare bit count, else UCS-2 (big endian). At most 24 characters. The "add country initials" bit is stored; no use of it was seen. | A0934D6C | read |
| 5.13 | PNN and OPL are read record by record after the start, then the idle screen is told to redraw. | A09355EA | read |
| 5.14 | SPN: up to 16 bytes in the SIM alpha coding (GSM 7-bit, or UCS-2 with 80, 81, 82). 6F14 and 6F18: up to 32 bytes, up to the first FF, as **plain GSM 7-bit only**. | A0935B90, A09497BC; A0935E7E, A08D3122 | read (80/81/82 inferred) |
| 5.15 | **National roaming:** three home networks are shown by SPN alone on another network, as at home: 214-04 on 214-01, 262-13 on 262-03 and 262-14 on 262-03. Not 262-13 when it has an SPN with bit 0 = 1. Without an SPN the usual order applies. This comes before everything else in the order. | A08D31B8, A08D319E, A093D319, A093C3CC | read |
| 5.16 | The second line is the SPN in every case of 5.2, also when it is spelled like the network's name. It is shown while registered, and in limited service. | A05C42B8, A08D332C | read |

## 6. SIM toolkit

### Profile, fetch, polling

| # | Fact | Source | Basis |
|---|---|---|---|
| 6.1 | **TERMINAL PROFILE** (A0 10 00 00 11), phase 2+ cards only, before the service table is read: `FF FF FF FF 7F 0F 00 DB 7F 00 00 1F 23 00 00 00 03`. Byte 8 is DF when one more feature (0x320) is on. | A09B9A6C, A093C586, A0CEC0A8 | read |
| 6.2 | If the card answers 67 xx, it is sent once more with only the first 9 bytes. | A0CED4E4, A0CED428 | read |
| 6.3 | Commands handled: 01–05, 10–15, 20–28, 35, 40–44 (type of command). | A0AA520C, table A0C6DFA4 | read |
| 6.4 | Profile's gaps: no card reader status, no card reader commands, no RUN AT COMMAND. Channels: CSD and GPRS, one at a time, TCP and UDP. | A09B9A6C | inferred (bits read by 3GPP 11.14) |
| 6.5 | **91 xx after any command**, not only toolkit ones, stores xx as the length to fetch. 90 00 after a later command clears it; 9E and 9F leave it. | A0CEC936 | read |
| 6.6 | The first 91 xx tells the toolkit process, which sends **FETCH** (A0 12 00 00 xx) through the SIM process's normal queue. While a proactive command is running, or until the files of section 4 are read, the note waits. | A0CEC936, A092D8F0, A09BB9AC | read |
| 6.7 | TERMINAL RESPONSE answered with 91 xx: the session goes on with the next FETCH. With anything else the session ends. | A09BB9AC | read |
| 6.8 | **At the start no toolkit poll is set.** The 27 s STATUS (3.8) is the only one. | A092D8A6, A09BB8F6 | read |
| 6.9 | **POLL INTERVAL:** rounded to seconds; less than 5 s becomes 5 s; 27 s or more becomes 27 s and needs no timer of its own. Otherwise a STATUS is sent every interval less 0.4 s. The answer gives the interval really used, in seconds. | A0B62308, A09BB8F6, A09BB832, A09BB81C | read |
| 6.10 | **POLLING OFF** ends only that timer; the 27 s STATUS stays. | A0B62674, A09BB8F6 | read |

### Commands the phone can't do

| Case | General result | Source |
|---|---|---|
| Unknown type of command | 31 | A09BA9E0 |
| Known type without a handler, or a wrong length | 30 | A09BA9E0, A09BA62A |
| Not a proactive command (first tag isn't D0) | 36 | A09BA62A |
| Wrong length coding (81 with less than 80), unknown REFRESH kind, feature switched off | 32 | A09BA62A, A092E138, A0B62308 |

All four read. A TERMINAL RESPONSE is always sent; without readable command details it carries zeros
(A09BA70C, read).

### SMS-PP data download

| # | Fact | Source | Basis |
|---|---|---|---|
| 6.11 | Condition: **s26, PID 7F or 7C, and message class 2**. It is checked before port addressing and message waiting. | A0D9F1A4, A0E2EDF0 | read |
| 6.12 | **Without s26** the message is handled like any other: port addressing, waiting indications, storing. Being class 2 it is then stored on the SIM. | A0D9F1A4 | read; the place of storing inferred |
| 6.13 | ENVELOPE (A0 C2 00 00 len): `D1 len`, `82 02 83 81` (network → SIM), `06 len` service centre address, `8B len` the whole SMS-DELIVER TPDU. Lengths above 7F as `81 len`. | A09BBEE8, A09BC10C | read |
| 6.14 | The message isn't acknowledged until the card has answered; if the toolkit is busy with another envelope or a refresh, it waits. **93 00 isn't retried.** | A09BBFB4, A092D8F0 | read |

| Card's answer | Sent to the network | Basis |
|---|---|---|
| 90 00 or 91 xx | RP-ACK without user data (91 xx then leads to a FETCH) | read |
| 9F xx, xx ≤ 80 | GET RESPONSE of xx bytes; RP-ACK with a delivery report: the message's own PID and DCS, TP-UD = the answer (at most 160 bytes) | read |
| 9E xx, xx ≤ 80 | GET RESPONSE of xx bytes; RP-ERROR cause 6F with a delivery report: TP-FCS **D5**, the message's PID and DCS, TP-UD = the answer | read |
| 9E 00 | RP-ERROR cause 6F, TP-FCS D5, no user data | read |
| 93 00 | RP-ERROR cause 6F, TP-FCS **D4** (toolkit busy), no user data | read |
| Anything else, or a failed GET RESPONSE | RP-ERROR cause **5F**, no delivery report | read |

Sources: A0CED4E4 (status words), A09BBFB4 (answer → report), A0D9F732 (report), A0D9F884, A0D9F89E
and A0E307A6 (RP-ACK for cause 0, else RP-ERROR). With 9E/9F the status of the GET RESPONSE itself
isn't used for the report; its 91 xx still leads to a FETCH (A0CED604, A0CEC936, read).

### REFRESH

| Kind | What the stock does | Source |
|---|---|---|
| 0: initialisation and full file change | Reports the card as gone, so the network side stops, then reads all files again (section 4, from the point after the PIN) and reports it ready. No power-off and no new PIN. | A092E138, A092DE32, A0CCAD86, A0CEDA2C |
| 1: file change | Reads only the listed files again and tells their owners. | A092E0C0, A092E4CA |
| 2: initialisation and file change | Reads all files again; only the PIN side is told of the restart, the network side isn't. Then as kind 1. | A092DE32, A0CEDB5E, A092E3B6 |
| 3: initialisation | As kind 2, without the list. | A092DE32, A092E3B6 |
| 4: reset | Refused with 20 00 while a data connection is open; GPRS is detached first. The PIN state is forgotten and the card switched off. | A092E2D4, A092E138 |

| # | Fact | Source | Basis |
|---|---|---|---|
| 6.15 | **During a call** kinds 0, 2 and 3 are refused with 20 02 (busy on call). | A092E2D4, A092E202 | read |
| 6.16 | Kinds 0–3 are answered **after** the work. Result 00, or 03 when files were read again for the list. | A092E3B6, A092DEF6 | read |
| 6.17 | Kind 1 or 2 with an unusable file list falls back to kind 0, with result 03. | A092E202, A092E0C0 | read |
| 6.18 | Reset: the card is started again afterwards. | A092E138, A092E5E4 | inferred |

**Not established:** the additional result byte for call control and SMS control envelopes; the
meaning of feature 0x320; whether a reset asks for the PIN again on the screen; what a download does
when its TPDU can't be decoded (no answer to the network was seen there, A09BBFB4).
