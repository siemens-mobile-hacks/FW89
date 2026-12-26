# Stock radio resource and mobility management on EL71

Causes, counters and timers of the stock's layer 3, which FW89's patches to Osmocom's layer 23 follow.
EL71 v45, Ghidra, Thumb bit cleared. Read from the code, unless a line says otherwise. Not checked on
air: there is no 2G network to test on.

## Changing the dedicated channel

| Subject | What the stock does | Addresses |
|---|---|---|
| ASSIGNMENT FAILURE | cause **0x6F** when the new channel doesn't answer; sent on the old channel | A0E3BEC2, A0E3BC18 |
| HANDOVER FAILURE | cause **8** (handover impossible) after a failed access, **3** when the handover timer ends; sent on the old channel | A0E3BFB2, A0E3C00E, A0E3BC18 |
| Unknown target cell | looked for during up to 4 s, then refused | A0E3C2DE |
| Starting time | counted by layer 1 in frames; the channel changes in that frame | A0A71BEA |
| Cipher Mode Setting element present | checked first: **0x6F** when ciphering is wanted and no CIPHERING MODE COMMAND was carried out in this connection, **0x5F** for an algorithm the phone doesn't have | A0E3AE50 |
| Element absent | the present setting goes to the new channel | A0DAE296 |
| Applying it | when the new channel starts, before its first command | A0BADF1A, A0BAF0FA |

"Carried out" includes a command for *no ciphering*: A0E3ADEE sets the flag for both, A0E3AD90 clears
it when the connection ends.

## Access to a cell

The channel request runs in state 3, and in state 4 after an IMMEDIATE ASSIGNMENT REJECT. The end of
T3126 is message 0x27; the tables of the two states (A10024E8, A1002550) give it to different handlers.

| Subject | What the stock does | Addresses |
|---|---|---|
| Special access classes | 11 to 15 count in the home network, 12 to 14 in the home country, none abroad | A0DADD32 |
| Emergency call | allowed unless bit 10 bars it; then a special class that counts and isn't barred is needed | A0DADD32 |
| First burst | in one of max(T, 8) slots | A0E3CEB2 |
| T3126 | T + 2S frames after the last burst, on a combined CCCH 2T + 4S + 24: 0.5 to 2.5 s. T is Tx-integer, S the table 3.1.1.1 of TS 44.018 | A0E3CF10; A100C6C3, A100C6B0, A100C6B5 |
| No answer until T3126 ends | the request fails and another cell is asked for, for 10 s, whatever its C2 | A0E3C98E, A0E3C920, A0DA9894 |
| Wait after a reject (T3122, and T3142 for packets) | ends when the location area or the cell identity changes | A0E3C816 |
| Rejected, and no assignment until T3126 ends | the request fails; the phone stays on the cell | A0E3C9A8, A0E3C920 |

## The signalling link

LAPDm on the main channel (SAPI 0). A0DA5B2A counts T200 down once per block of the channel, from the
block that carries the frame. An unanswered SABM is repeated five times on every channel. The two
values are in the table A1000888.

| Channel | T200, blocks | About | Repeats of a frame (N200) |
|---|---|---|---|
| FACCH/F | 8 | 160 ms | 34 |
| FACCH/H | 5 | 200 ms | 29 |
| SDCCH | 1 | 235 ms | 23 |
| SACCH | 3 | 1.4 s | 5 |

## What the phone says about itself

| Subject | What the stock does | Addresses |
|---|---|---|
| Voice group and broadcast calls | not supported, in every classmark 2 | A0F019A8, A0F018A0 |
| Classmark 3 available | always set | A0F019A8, A0F018A0 |
| CM service prompt | supported; FW89 says no, as it doesn't handle one | A0F019A8 |
| Revision | 2 when the cell's system information is of release 99, else 1. FW89 always says 1 | A0F019A8 |

## Location updating

| Subject | What the stock does | Addresses |
|---|---|---|
| Failed attempt | counted; tried again after **15 s** (T3211) three times | A0E38D94 |
| Fourth failure | T3212 starts with its whole period, and one search for all networks is asked for unless one is running or queued | A0E38D94, A0DA66EE, A0E38374 |
| Another cell afterwards | compared with the cell of the failure: another area or network starts the count again, another cell of the area gets one attempt | A0E38978, A0E3849E, A0E385E4 |
| Reject causes 13 and 15 | the area goes to the roaming list and another one is looked for. TMSI, area and key are kept, only the update status changes | A0DA73E4, A0DA7356, A0CE9594 |
| Reject causes 11 and 12 | TMSI, area and key are deleted too | A0DA73E4, A0CE9594 |
| Switch-off | the IMSI detach gets up to **5 s** | A0DA6E00 |
| T3212 | runs in steps of 6 minutes | A0DA65C8 |
| First start of T3212 | a random number of steps from 1 to the cell's value | A0DA6666 |
| Another value in a new cell | the rest modulo the new value; the whole value when that is 0 | A0D442E4 |

## Choosing a network

| Subject | What the stock does | Addresses |
|---|---|---|
| Bands searched | GSM 850, 900, 1800 and 1900, limited to those that the phone's band mask allows | A0FED0BC, A0CE5584, A0E3B938 |
| Search without a result | a pause of **20 s**, or **60 s** with the power-save search setting, before the next one | A0DA769C, A0D444AE, A0D4435C, A0D443AA |
| Lists of refused areas | both cleared every **43200 s** (12 h), counted from the start or the SIM's removal | A0D4345A, A0D434B0 |
| Search for a better network | automatic selection only; first after **120 s**, then every *n* × 6 minutes with *n* from the SIM. Above 80 *n* becomes 10; 0 means never | A0DA7C6A, A0CE934C, A0E398E6 |
| What is better | in the home country the home network; elsewhere an entry of the user's or operator's list for the same country before the present network's, unless forbidden | A0DA7B04 |
| Same country | the same MCC, or both in the North American range | A0CE4E72 |
| No last network | the candidates start with the home network | A0CE8856 |
| Order | last network, its equivalents, home network, user's list, operator's list, strong ones at random, the rest. In a search for a better network the first two are left out | A0CE8856 |
| Equivalent networks | taken from LOCATION UPDATING ACCEPT or a GPRS accept, at most five, without forbidden ones; an accept without a list clears them | A0CC9824, A0E38EEA |
| Forgotten | after a failed update that leaves the phone "not updated", and after a reject except causes 12, 14 and 15 | A0E38D94, A0E3902E |
| Use | cells of an equivalent network are selected and reselected like the network's own | A0E3D072, A0E3D086 |

### Choosing the network by hand

- The setup's *Choose network* asks *automatic* or *manual* (`A07940F4`); the choice itself is
  `Net_SetAutomaticSelection` (`A09358B8`). Only the way is kept, not a network: a start in manual mode
  goes to the SIM's last one.
- *Manual* searches at once behind a popup that can be cancelled (`A070D36E`), with an error popup when
  the search fails. The list (`A070D582`) marks the forbidden networks and lets them be chosen.
- A choice returns to the idle screen and goes to the network scan (`PlmnScan_SelectEntry`,
  `A09C3F24`). The next change of the registration shows *connected*, or *Please select new network*
  (`A066F748`, `A070D738`).

## Access point, user and password

The protocol configuration options of the EL71's context request (`GAPI_SendPcoOptions`, `A0D372F2`)
begin with the configuration octet 0x80 and stay below 251 bytes. In this order:

1. a CHAP challenge and response (0xC223), or a PAP request (0xC023);
2. an IPCP request (0x8021).

- **Authentication** (`GAPI_SetAuthentication`, `A0D3715A`). Type 1 is a PAP Authenticate-Request with
  identifier 1; user and password have at most 94 bytes together. Type 2 is CHAP: a 20-byte challenge that
  the phone makes itself, and its MD5 response.
- **DNS** (`GAPI_SetDnsServers`, `A0D36C58`). Without servers of the profile, an IPCP Configure-Request
  with identifier 1 and 16 bytes asks for them: options 0x81 and 0x83, both 0.0.0.0.

## Loss of the cell

| Subject | What the stock does | Addresses |
|---|---|---|
| What counts | the phone's own paging block, wherever it is in the paging period | A0DB1600, A0DAA95C |
| The counter | starts at 90 / BS_PA_MFRMS; 4 down for a bad block, 1 up for a good one, never above the start | A0DAAA90, A0DADB98 |
| Below 1 | starts again and a cell is selected again | A0DADB98 |

## Calls

What ends a call with an announcement is in [gsm-call.md](gsm-call.md#disconnect-with-an-announcement).

| Subject | What the stock does | Addresses |
|---|---|---|
| T310 | **30 s** from CALL PROCEEDING to ALERTING, not started when the last progress description is 1, 2 or 64 (the network's own tones); PROGRESS stops it | A0EFFEAC, A0E2A4C8, A0F002F6, A0F0058A |
| No answer to SETUP | RELEASE COMPLETE with cause **102** | A0E2B1E4 |
| No answer to DISCONNECT | RELEASE, with the stored cause or **102** | A0E2AA7E |
| No answer to RELEASE | repeated once after **30 s** (T308); after another 30 s the call is dropped | A0E2AA7E |
| STATUS with call state 0 | the network has no such call: RELEASE COMPLETE with cause **101**, and the call ends | A0F00274 |
| EMERGENCY SETUP | has the bearer capability of a speech call. The emergency category is sent only when the USIM's list gives one; a GSM SIM's has none | A0D34554 |
| Offered data or fax call | each parameter of the bearer is checked before the call is confirmed; the stock carries data, FW89 does not | A0D35688 |
| Speech versions | full-rate AMR, half-rate AMR, EFR, half rate, in this order, with half rate preferred. A list in EELITE block 68 can change it; it is empty in the dump | A0D33A36, A0D33AAA, A0D33902 |
