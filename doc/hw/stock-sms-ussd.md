# SMS, USSD and call timers of the stock firmware

What the stock EL71 v45 does with incoming short messages, network-started USSD, repeated and
multi-part sending, the SUBMIT fields, the IMEISV, and the time limits of hold, join and key tones.
Addresses are from Ghidra with the Thumb bit cleared. "read" means seen in the code, "inferred" means
concluded from names, constants or neighbouring code. Nothing here is checked on air.
Layer 3 timers and causes are in [gsm-layer3.md](gsm-layer3.md), the AT command tables in
[stock-gsm.md](../../third_party/siegsm/doc/stock-gsm.md). Numbers starting with 0x are hexadecimal;
PID, DCS and FCS values are always hexadecimal.

## 1. Sorting of incoming SMS

The tests run in this order; the first match decides (A0D9F1A4, reached from A0D9F69A).

| # | Message | What happens | Source | |
|---|---|---|---|---|
| 1.1 | TPDU cannot be decoded | RP-ERROR 111, nothing else | A0D9F69A | read |
| 1.2 | PID 40 in an SMS-DELIVER | RP-ACK; not stored, not shown | A0D9F026 | read |
| 1.3 | WAP push: UDH, 8-bit, destination port 2948 or 4445 | to the WAP client, only if one is registered | A0E2FD24, A050D336 | read |
| 1.4 | text starts with `//WD` or `//PP ` | to a registered client, same condition as 1.3 | A0E2FC9C, A0E2FD94, A100B764 | read |
| 1.5 | text starts with a Siemens `//SEO` prefix (7 or 8 bit) | to the download process | A0719C7C | read |
| 1.6 | PID 7F or 7C, class 2, and the SIM service flag set | SIM data download (table below) | A0E2EDF0 | read; flag = "SMS-PP download" inferred |
| 1.7 | destination port in the 10-entry port table | to that process; the table stays empty in v45 | A0D9EE3E, A0D9EDBC, A0D9ED54 | read; "empty" inferred: nothing calls the register function |
| 1.8 | message waiting by DCS, CPHS or UDH | see "Message waiting" | A0D9F1A4 | read |
| 1.9 | everything else | stored as an ordinary message | A0E2F490 | read |

- Without the service flag or without class 2, a PID 7F/7C message is an ordinary message (read,
  A0E2EDF0). PID 7D and 7E have no handling of their own; the ExEn game test is switched off
  (A0E2E61C, read).
- A message for a port nobody listens on is stored like any other. The network gets no error
  (A0D9F1A4, read).
- The WAP client joins the parts itself: at most 20 parts, 3 messages at a time (A05EADE8, read).
- The message layer above the store marks ports 5503, 5505, 5506, 5507, 5512, 5514 and 9204–9207 as
  application ports (A09CE9C2, A0AA8D06, read). So vCard (9204) and vCalendar (9205) messages, and
  messages for a Java port, are stored first and recognised afterwards (inferred; Java: A0AF4708,
  A0AF3868).

### SIM data download answers

| # | SIM status word | Answer to the network | Source | |
|---|---|---|---|---|
| 1.10 | 90, 91 | RP-ACK | A09BBFB4 | read |
| 1.11 | 9F | RP-ACK with DELIVER-REPORT: PI 7, PID and DCS of the message, response data (max 160 bytes) | A09BBFB4, A0D9F732 | read |
| 1.12 | 9E | RP-ERROR 111, TP-FCS D5, with the response data if there is any | A09BBFB4 | read |
| 1.13 | 6F | RP-ERROR 111, TP-FCS D5 | A09BBFB4 | read |
| 1.14 | 93 | RP-ERROR 111, TP-FCS D4 (busy) | A09BBFB4 | read |
| 1.15 | other | RP-ERROR 95 | A09BBFB4 | read |

### Class and storage

| # | Fact | Source | |
|---|---|---|---|
| 1.16 | A class exists for DCS 1x, 3x, 5x, 7x and F0–F7 (low 2 bits). All other DCS: no class | A0D9EE70 | read |
| 1.17 | Class 0: kept in RAM only, never on the SIM or in flash. Always position 0, so a new one overwrites the last | A0E2F490, A0D4221C, A0E2EFBC | read |
| 1.18 | Class 0 is shown at once through the USSD/flash display, with sound event 0x10 | A05C171A, A05C1C6A | read; the link from the store to it inferred |
| 1.19 | Class 1: phone memory; if full, the preferred storage order | A0E2F490 | read |
| 1.20 | Class 2: SIM only | A0E2F490 | read |
| 1.21 | No class, class 3, status reports: preferred storage, then the other one | A0E2FC2E, A0E2FC04 | read |
| 1.22 | Preferred storage: setting A8EFA453, 1 = SIM first, else phone first. The phone holds 100 | A0E2FBEC, A0E2FBF8, A0D41FB8 | read |
| 1.23 | AT+CNMI routing can send messages to the PC instead (not stored, except class 2). Off by default | A0D41C36, A0913962, A09144D4 | read; default inferred |
| 1.53 | A long message is announced once, when no part is missing any more; one that stays incomplete is never announced | A00ACAF6 (`OpSmsDev_StoreFragment`), A00C59E2, A00C52DC | read |
| 1.54 | The parts of a long class 0 message aren't joined: each is shown for itself, one after the other | A05C171A, A09C4182, A09C4278 | read |

### Replacing

| # | Fact | Source | |
|---|---|---|---|
| 1.24 | PID 41–47 and 5F (return call) replace an older message. 40 does not | A0D9EFFC, A0D9F016 | read |
| 1.25 | The older one must be an SMS-DELIVER with the same PID byte and the same originating address (length, type, digits) | A0F00B08 | read |
| 1.26 | Service centre and read/unread state are not compared | A0F00B08 | read |
| 1.27 | Two different parts of the same long message do not replace each other | A0F00B08 | read |
| 1.28 | Match: overwritten in place, same storage and position. The search covers all storages from the first SIM record on | A0E2F208, A0E2F930, A0E2F9CA | read |
| 1.29 | No match: stored as a new message | A0E2F490 | read |

### Full memory and errors

| # | Fact | Source | |
|---|---|---|---|
| 1.30 | No free place anywhere: RP-ERROR 22, and EF-SMSS byte 1 bit 0 is cleared | A0E2F1AC, A0E2F77A, A0F00A34, A0F009F8 | read |
| 1.31 | The required storage is full but another has room (class 2 with a full SIM): RP-ERROR 111 | A0E2F77A | read |
| 1.32 | Write error: RP-ERROR 111, or 22 if nothing is free | A0E2F77A | read |
| 1.33 | These errors carry no TP-FCS | A0E2F77A | inferred: the report buffer is empty |
| 1.34 | Space is free again and the bit was 0: RP-SMMA is sent and the bit is set | A0F00A42 | read |
| 1.35 | The code that would answer FCS D3 with RP 22 is switched off by a flash constant | A0D9F5B4, A0D9F806, A0FF3684 | read |
| 1.36 | Faulty RP messages are answered with RP-ERROR 81, 95, 96, 97 or 98 | A0E30704 | read |
| 1.37 | A DELIVER is refused only when it ends inside a mandatory element. An address is cut at 20 digits (11 bytes) and a text at what is there | A0DA5566, A0E3580A, A0E358B0 | read |

### Message waiting

| # | Fact | Source | |
|---|---|---|---|
| 1.37 | DCS with (DCS & F4) = C0: discard; D0 and E0: store. Bit 2 must be 0 | A0F00968 | read |
| 1.38 | DCS bit 3 = on/off, bits 0–1 = kind (0 voice, 1 fax, 2 e-mail, 3 other) | A0F00992, A0F0099A | inferred |
| 1.39 | By DCS the count is 0xFF (unknown) when on, 0 when off | A0D9F1A4 | read |
| 1.40 | UDH element 01, length ≥ 2: byte 1 bit 7 = store, bits 0–6 = kind (only 0–3 accepted); byte 2 = count, 0 = off. Several elements are allowed, one per kind | A0D43E24 | read |
| 1.41 | CPHS: originating address length 4, type D0. Byte 1 is 10 or 11 (on/off in bit 0), bit 7 = line 2; byte 2 & 3F must be 0 | A0E2E7B0 | read |
| 1.42 | CPHS with no text or exactly one space: not kept. Any other text: kept | A0E2E7B0 | read |
| 1.43 | Keep or drop: if UDH and DCS are both present, kept if either says store. Otherwise UDH decides, else CPHS, else DCS | A0E2E674 | read |
| 1.44 | A dropped message is acknowledged with RP-ACK. The indication is processed either way | A0D9F1A4 | read |
| 1.45 | Voicemail state is taken from CPHS first, else UDH kind 0, else DCS kind 0. Line 2 only with ALS on | A0D9F1A4 | read |
| 1.46 | State goes to EF-MWIS (6FCA) record 1 if the SIM has it, else to RAM; the time stamp per kind is kept too | A0CC934C, A0D9F178 | read |
| 1.47 | CPHS SIM: EF 6F11, low nibble line 1, high nibble line 2; A = on, 5 = off | A0E2E820 | read |
| 1.48 | EEPROM block 5030 byte 0x0E bit 0 holds line 1 too, inverted (0 = on) | A0940A5E, A0940A72 | read |
| 1.49 | Shown as one entry per kind in the missed-events list | A05DAB5E, A05DA078, A09369C6 | read |
| 1.50 | The phone clears the voicemail state (6F11, EEPROM, RAM) itself when the user calls the mailbox | A05BD018 | read; "mailbox call" inferred |
| 1.51 | **An icon in the idle screen's bar** (0x27B, the first after the signal) stays while the missed-events list has an entry of certain types (mask 0x1CCC): all kinds of 1.49 are one of them (type 12), missed calls aren't. It is the same icon for voicemail, fax, e-mail and others | A05C253E, mask at A05C2810; A05DFBBC, A05DF970, A05E0AAE | read |
| 1.52 | Looking at the list keeps the entries of type 12, so the icon goes only when the network says that nothing waits (or with 1.50) | A05DD4F2 | read |

Not established: what else besides ports 2948/4445 the WAP test accepts (a special header element,
probably WCMP); how the UI treats vCard and vCalendar messages after they are stored.

## 2. USSD started by the network

### Checks on REGISTER

"Reject 81/2" means a reject component with problem tag 81 and code 2. Every reject travels in
RELEASE COMPLETE, which ends the transaction.

| # | Case | Answer | Source | |
|---|---|---|---|---|
| 2.1 | Operation 3C (Request) or 3D (Notify) | goes on to the UI | A0DA1EE0 | read |
| 2.2 | Other operation | reject 81/2; operation 74: 81/1 | A0DA1EE0 | read; unlike 24.080, where 81/1 is "unrecognized operation" |
| 2.3 | Component is not an invoke | reject 80/1 | A0DA1EE0 | read |
| 2.4 | Component cannot be decoded | reject 80/0 without invoke id | A0DA1EE0 | read |
| 2.5 | Component header broken | reject 80/2 | A0DA2344 | read |
| 2.6 | Argument missing or wrong | reject 81/2 | A0DA2344 | read |
| 2.7 | No memory | reject 81/3 | A0DA2344 | read |
| 2.8 | Linked id unexpected / wrong | reject 81/7 / 81/5 | A0E317AC | read |
| 2.9 | No component at all | release with cause 29 | A0E30EDC | read |
| 2.10 | Another SS transaction is open | return error 72 (ussd-Busy) in RELEASE COMPLETE | A0DA2344, A0DA1796 | read |

The argument is the DCS and at most 160 bytes of text (A0E29A74, read).

### Behaviour

| # | Fact | Source | |
|---|---|---|---|
| 2.11 | The UI answers return error 72 if a higher-priority text is on display or a flash message is being read | A05C1AC4 | read |
| 2.12 | Otherwise, text that cannot be decoded: return error 71 (unknown alphabet). Busy is tested first | A05C1AC4 | read |
| 2.13 | Display priority: request, notify, result of an own request, flash SMS. A request replaces the others; a notify is refused while a request is shown | A05C12EE | read |
| 2.14 | Notify: the empty return result is sent at once, before the text is shown | A05C1AC4, A0937016, A0DA24E4 | read |
| 2.15 | Request: nothing is sent until the user answers, then a return result with DCS and text | A0DA25D4 | read |
| 2.16 | Errors 71 and 72 from the UI go out in FACILITY | A0DA268A | read |
| 2.17 | Shown with sound event 0x10 and the light on, until dismissed. A running call does not refuse USSD | A05C1314 | read |
| 2.18 | No time limit while the user reads a notify or types an answer | A0FF3B84–A0FF3C5C | read |
| 2.19 | After any answer, and after the phone's own request, it waits 60 s for the network to answer, release or go on | A0D42AC0, A0DA227A | read |
| 2.20 | During those 60 s a further request or notify by FACILITY in the same transaction is accepted | A0DA153A | read |
| 2.21 | 60 s over: RELEASE COMPLETE without cause, the UI is told (0x211A) | A0DA1A32 | read |
| 2.22 | FACILITY while a notify or request is still open: release with cause 98 | A0DA2594 | read |
| 2.23 | The network releases while the user types: "USSD connection terminated. Reply not possible." | A066E98C, A066EBD2 | read |
| 2.24 | Abort by the user: RELEASE COMPLETE without a component | A0DA1858 | read |
| 2.25 | The phone's own request (operation 0x3B) is refused by a release with cause 29, or by reject 81/1: the text is unpacked and sent once more as operation 0x13 with an IA5String, and the 60 s start again. A second refusal is final | A0DA1898, A0E314E8, A0E3130E, A0E3167E | read |

### Answer text (also used for the phone's own requests)

| # | Fact | Source | |
|---|---|---|---|
| 2.25 | Always GSM 7 bit with DCS 0F, never UCS-2 | A066E796, A093709E | read |
| 2.26 | 1 to 182 septets; characters of the extension table count twice. Outside that: error 0x2108 | A070F366 | read |
| 2.27 | Length mod 8 = 7: the 7 spare bits are filled with CR | A093709E, A09C03E4 | read |
| 2.28 | A text that ends with CR on an octet boundary gets no special handling | A093709E | read |

Not established: whether closing a request on the screen without an answer always takes the abort
path 2.24.

## 3. Repeating a failed SMS

There are two levels: the transfer layer, and above it the message application.

| # | Fact | Source | |
|---|---|---|---|
| 3.1 | The transfer layer repeats at once, without a delay | A0E2EC2E | read |
| 3.2 | Same TPDU and TP-MR with TP-RD = 1 (SMS-SUBMIT only). RP-MR goes up with every transmission | A0E2EC2E, A0E300A2 | read |
| 3.3 | Number of repeats from a byte in the send request: 1–4 → that value minus 1; 0 or above 4 → 2 | A0E2E9A2, A0FF3680 | read |
| 3.4 | Messages sent from the phone's own menus set the byte to 1: no repeat at this level | A09C5666, A09C58E8 | read |
| 3.5 | So the default of 2 can only apply to other senders: AT+CMGS, AT+CMSS, SIM toolkit | A09150A6, A0915430, A0B63200 | inferred: their byte was not read |
| 3.6 | Never repeated: RP causes 1, 8, 10, 21, 28, 30, 95, 96, 97, 99 | A0E2ED96 | read |
| 3.7 | Repeated: every other RP cause, CP-ERROR, missing CP-ACK, RP timer expiry, MM/RR failure | A0E2ED96, A0E2EC2E | read |
| 3.8 | Below that, CP-DATA without a CP-ACK is repeated 2 times, 14 s apart | A0E2DE9A, A0E2DD28, A0E2D9D6 | read |
| 3.9 | The RP timer is 44 s | A0E2FF04, A0E30318 | read |
| 3.10 | After a repeat, TP-FCS C5 (duplicate rejected) counts as success | A0E2EC2E | read |
| 3.11 | RP causes 47, 50, 69 mark GPRS as unusable for SMS, so the repeat goes circuit-switched. The mark is cleared after 10 attempts | A0DA3482, A0DA3422, A0DA3556 | read |
| 3.12 | Message application, single-part message: a failure ends it, no repeat | A0AABEBC | read |
| 3.13 | Message application, multi-part: the failed part is sent again after a delay in seconds, TP-RD = 1 and the old TP-MR, whatever the cause | A0AABEBC, A0AABCCA | read |
| 3.14 | A part goes out only after the one before it succeeded. After the final failure the later parts are not sent; the parts already sent are marked | A0AAC10C, A0AABEBC | read |

Not established: the count and the delay of 3.13. They are two bytes (+0xC and +0xD) of the send
parameter object; the code that sets them was not found.

## 4. Connection kept open between parts

| # | Fact | Source | |
|---|---|---|---|
| 4.1 | A mode byte (A8EFA452) goes with each RP-DATA to RP and CP: 0 off, 1 more messages follow, 2 permanent (AT+CMMS=2) | A0AABCCA | read |
| 4.2 | The first part of a multi-part message sets 1; the last part sets 0 before it is sent; a failure sets 0 | A0AABE02–A0AABE24, A0AACA20 | read |
| 4.3 | Mode on, CP-DATA with the RP-ACK or RP-ERROR arrives: no CP-ACK. A new MM connection (CM SERVICE REQUEST, type SMS) is requested at once | A0E2DA2A, A0DA35FE, A0D9EB94 | read |
| 4.4 | The next CP-DATA uses the next transaction id, (old + 1) mod 7, and is itself the acknowledgement. The old CP-ACK is then never sent | A0E2DE9A, A100B34C, A100B39C | read |
| 4.5 | A part that is ready before the connection is granted is held and sent when it is | A0E2DDCC, A0E2DD80 | read |
| 4.6 | RP waits 5 s for the next part; the part stops the timer | A0E2FFAC, A0E30152, A0E303C8 | read |
| 4.7 | 5 s over: the connection is released, the mode returns to 0 unless it is 2 | A0E3038C, A0D41E52 | read |
| 4.8 | Release while the new connection is not granted yet, or its request failed: CP-ACK with the old transaction id, then release | A0E2DD9E, A0E2DDBA | read |
| 4.9 | Release after the new connection was granted: no CP-ACK | A0E2DBBA | read |
| 4.10 | The 5 s wait also starts after a failed transfer if the mode is on | A0E3059A | read |

## 5. Message reference

| # | Fact | Source | |
|---|---|---|---|
| 5.1 | TP-MR is taken once per message, right before the first transmission, after the SIM toolkit had its say. Repeats keep it | A0F00A74, A0E2EB16 | read |
| 5.2 | SIM with EF-SMSS (6F43): byte 0 is the last value used. The new value is that + 1 mod 256, written back at once, before sending | A0F00A74 | read |
| 5.3 | No EF-SMSS: byte 2 of EEPROM block 5015, through its RAM copy | A0F00A74 | read |
| 5.4 | A new SIM gets no special first value: its byte 0 + 1 (FF gives 0) | A0F00A74 | read |
| 5.5 | The reference of long messages is a separate counter: EEPROM block 5015 +0x10, 2 bytes, written at once | A0941286, A094129E | read |
| 5.6 | It is raised until no stored message uses the value; the high byte is always 0 | A09CCDA0 | read |

Not established: when the RAM copy of 5.3 reaches the flash.

## 6. Fields of SMS-SUBMIT

"Profile" is the active SMS profile, filled from EF-SMSP (6F42) or EEPROM block 5015.

| # | Field | Value | Source | |
|---|---|---|---|---|
| 6.1 | TP-VPF | always 2 (relative) | A09C5666, A0E35990 | read |
| 6.2 | TP-VP | last byte of the EF-SMSP record if it is marked present and the record is 28–80 bytes long; else EEPROM 5015 +1 | A08D41C6, A08D3FEC, A0941224 | read |
| 6.3 | TP-VP without any value | FF (maximum) | A08D4246, A0AABBF0 | read |
| 6.4 | TP-PID | from the profile (EF-SMSP or EEPROM 5015 +0); 0 without a value | A08D4142, A0941210, A0AABBF0 | read |
| 6.5 | TP-PID that is a replace type | set to 0 when a flag in the send parameters asks for it | A0AABCCA | read; who sets the flag: not established |
| 6.6 | TP-RD | 0; 1 on a repeat | A0E2EC2E, A0AABCCA | read |
| 6.7 | TP-SRR | profile setting; a send flag can force 0 | A08D3D96, A08D3E0E, A07554AA | read |
| 6.8 | TP-RP | profile setting | A08D3D96, A08D3E0E | read |
| 6.9 | Service centre | the message's own, else the default | A0E2E9A2 | read |
| 6.10 | Bearer | profile setting "SMS via GPRS": bearer preference 3 when on, 0 when off | A0754550 | read; meaning of 3 and 0 inferred |

A saved message that asked for a reply path is sent through the service centre and with the PID kept
with it, if it has them (A0754550, read).

## 7. IMEISV

| # | Fact | Source | |
|---|---|---|---|
| 7.1 | Mobile identity of length 9, type 3: 14 IMEI digits, 2 digits software version, filler F | A0CC968A | read |
| 7.2 | The software version is a compiled-in byte, 45 in BCD: digit 15 = 4, digit 16 = 5 | A04E7BB8, A008FC50 | read |
| 7.3 | It equals the firmware version shown to the user, "45" | A04E7BAC | read; that other releases follow the same rule is inferred |
| 7.4 | Used in the MM identity answer, the GMM identity answer, and the GMM authentication and ciphering response | A0E32704, A0E32774, A0E0876E, A0E0777A | read |

## 8. Time limits of hold, join and key tones

| # | Request | Limit | At the end | Source | |
|---|---|---|---|---|---|
| 8.1 | HOLD, RETRIEVE | 10 s, one timer for both together (swap) | failure to the call layer; success only if the hold was already confirmed | A0E2B8F8, A0E2B880, A0E2BAFE | read |
| 8.2 | Join (BuildMPTY) | 7 s | the calls go back to "not joined", failure to the call layer | A0E2B970, A0E2BB84, A0D9D722 | read |
| 8.3 | Split | 10 s | as 8.2, back to joined | A0E2B9BE, A0E2BBEA | read; "back to joined" inferred |
| 8.4 | Call transfer | 10 s | failure to the call layer | A0E2BA02, A0E2BC86 | read; outcome inferred |
| 8.5 | START DTMF | 10 s | failure code 1; the tone queue is emptied | A0E2B29E, A0E2B372 | read; the emptying inferred |
| 8.6 | STOP DTMF | 10 s | failure code 3; as 8.5 | A0E2B234, A0E2B2AC, A0E2B372 | read; the emptying inferred |

- Hold expiry puts the states back: the call that was to be held is active again, the call that was
  to be retrieved is held again. No call is released, and a new request is possible at once
  (A0F00764, A0F0074C, A0D9D8E4, A0D9D95C, A0F008B4, read).
- START DTMF ACKNOWLEDGE must carry the digit that was sent (A0E2B2C4, read).
- Key pressed in a call: START DTMF at the press, STOP DTMF at the release. A release that comes
  before the START acknowledgement waits for it (A0664F16, A0D9E59C, read).
- Digit strings: STOP follows directly on the START acknowledgement, so the network's answer time
  sets the tone length (A0D9E59C, read). `+` in a string is a pause of 3 s (A0D9E334, read).
- The phone sets no minimum and no maximum tone length: the tone code read has no timer besides the
  pause (A0D9E2D2, A0D9E334, A0D9E59C, A0D9E65E; inferred, not every handler was read).
- Key tones are sent only if the DTMF setting is on and a call is active (A0664F16, read).

Not established: which message the user sees when one of these limits runs out.
