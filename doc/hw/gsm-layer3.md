# Stock radio resource and mobility management on EL71

Causes, counters and timers of the stock's layer 3, which FW89's patches to Osmocom's layer 23 follow.
EL71 v45, Ghidra, Thumb bit cleared. Read from the code, unless a line says otherwise. Not checked on
air: there is no 2G network to test on.

## Changing the dedicated channel

| Subject | What the stock does | Addresses |
|---|---|---|
| ASSIGNMENT FAILURE | cause **0x6F** when the new channel doesn't answer; sent on the old channel | A0E3BEC2, A0E3BC18 |
| Starting time | counted by layer 1 in frames; the channel changes in that frame | A0A71BEA |
| Cipher Mode Setting element present | checked first: **0x6F** when ciphering is wanted and no CIPHERING MODE COMMAND was carried out in this connection, **0x5F** for an algorithm the phone doesn't have | A0E3AE50 |
| Element absent | the present setting goes to the new channel | A0DAE296 |
| Applying it | when the new channel starts, before its first command | A0BADF1A, A0BAF0FA |

"Carried out" includes a command for *no ciphering*: A0E3ADEE sets the flag for both, A0E3AD90 clears
it when the connection ends.

### Handover

| Subject | What the stock does | Addresses |
|---|---|---|
| Order of things | the link is suspended, then the cell is looked for, always, for up to **4 s**; the starting time is corrected to the new cell's frames afterwards | A0E3C3F6, A0E3C2DE, A0E3C1BC |
| Non-synchronised | access bursts until PHYSICAL INFORMATION, whose timing advance is taken; T3124 is **675 ms** on an SDCCH, else **320 ms** | A0E3BF26, A0E3C090 |
| Synchronised | the advance is the old one plus the difference of the two cells' frame starts: (x + 2) / 4 with x in TPU ticks, x above 5000 taken as negative; a little under zero is 0 | A0DAD594 |
| Out of range (above 63) | cause 8, or 63 with the command's NCI bit | A0DAD594, A0E3BFF4 |
| Pre-synchronised | the command's timing advance, **1** without one | A0DAE34C |
| Pseudo-synchronised | refused with cause **0x5F** before anything is left | A0DAE34C |
| HANDOVER COMPLETE | with the mobile time difference when the command's ROT bit asks: old minus new frame number × 2500 + (x + 2) / 4 + the old advance, 21 bits | A0DAD594, A0E3BD04 |
| HANDOVER FAILURE | on the old channel: cause **0** when the cell isn't found, **3** when T3124 ends, **8** after a failed access | A0E3BB54, A0E3C264, A0E3C00E, A0E3BFB2, A0E3BC18 |

FW89 follows this (`mobile-handover.patch`), but doesn't take the synchronised advance modulo 256: there a
difference far out of range can come back as a valid one.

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

## Call re-establishment

When the radio link of a call is lost, the phone looks for a cell and asks it to go on with the call (TS 24.008, 4.5.1.6; TS 45.008, 6.7.2). A connection that the network released is not re-established.

| Subject | What the stock does | Addresses |
|---|---|---|
| Trigger | the radio link counter below 1 (message 23h to RR: 1 down for a bad SACCH block, 2 up for a good one), or a lost signalling link (message 3Ch). RR tells MM (message 5, cause 305h) and releases the link locally | A0DADBF4, A0E3BE92 |
| MM | suspends every active connection and tells its owner; state 17, "wait for re-establishment" | A0E3788E, A0E3671C, A0F024D2 |
| Calls kept | only those in the states active and modify. A call in any other state ends; when none is left, so does the attempt | A0E2B45A, A0FFE4E8, A0E2A89A, A0E2AEF6 |
| Time to find a cell | **18 s** (3900 frames) | A0DA87C6, timer A8F38860 |
| Cells tried | the serving cell and the cells of its neighbour list, at most **6**, with a permitted NCC | A0DAA21E, A0DB0138, A0DA870C, A0DA9822 |
| None found | cause 309h to MM: the calls are released, and the ordinary cell selection goes on | A0DAA1C6, A0E37F30 |
| Found | CM RE-ESTABLISHMENT REQUEST with key sequence, classmark 2, identity and, with a TMSI, the stored location area | A0E37F6E |
| Channel request | the re-establishment causes, by the rate of the lost channel and the cell's NECI | A0E3CDB0 |
| Answer | awaited for **15 s** (T3230). CM SERVICE ACCEPT or ciphering resumes all calls. CM SERVICE REJECT, the time's end or a failed access releases them; after the time's end the network gets another **10 s** to release the channel | A0E37E2C, A0E36C30, A0E3679C, A0E36E5C, A0E3716C, A0E37E1C |
| Requests meanwhile | another call, hold, retrieve and modify are refused. Ending the last call ends the attempt at once | A0E2B68C, A0E2B6D6, A0E2B0E0, A0E2B6FE |
| What the user gets | on the loss the "call dropped" tone, 425 Hz, three times 200 ms on and 200 ms off, and a message to the call application (6007h); on success a tone of 860 Hz, three notes of 230 ms, and another message (6008h) | A09BD94C, A09BD9F2, table A0219270, tones A02166F4 and A02167C0 |

The stock decodes the cell's "call re-establishment allowed" bit (A0E33BAA), but no use of it in the choice was found. TS 45.008 forbids the attempt on a cell that doesn't allow it, and FW89 follows that.

FW89 does the same (`mobile-reestablish-*.patch`) except that

- END while the phone searches ends all calls. The stock keeps a second one and sends the first one's DISCONNECT later.
- the carriers are ordered by one new power measurement, not by the averages of the last 5 s.
- the first tone comes from the loudspeaker or the headset, as the profile's volume allows, and there is no second one: the speech path is open again by then.
