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

FW89 changes the dedicated channel by a timer that runs from the last block received, in steps of 10 ms: up to a
few frames after the starting time, never before it. The stock compares frame numbers (A0A71B70, A0B1EB42).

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
| A request for a connection meanwhile | stays in MM's queue while an update runs or a channel is set up or released, and is taken up in the next state that has a use for it. After given-up attempts it starts an update itself and waits for the result | A0E38140, A0E38228, A0E3771E, A0E38268, state tables from A10010EC |
| A request while the network still has to release the channel | refused, once RR has released it | A0E37BDE, A0E38344 |
| T3212 | runs in steps of 6 minutes | A0DA65C8 |
| First start of T3212 | a random number of steps from 1 to the cell's value | A0DA6666 |
| Another value in a new cell | the rest modulo the new value; the whole value when that is 0 | A0D442E4 |

## Choosing a network

| Subject | What the stock does | Addresses |
|---|---|---|
| Bands searched | GSM 850, 900, 1800 and 1900, limited to those that the phone's band mask allows | A0FED0BC, A0CE5584, A0E3B938 |
| No cell found | a pause of **30 s**, or **10 s** with the fast search on, before the next search (message 9 arms timer 0x22 with the byte A8EFA814). It stays the same however long there is no cell, with a SIM, without one and while the SIM waits for its PIN ([clocks.md](clocks.md) fact 52) | A0E3949E, A0D443FA, A0D4435C |
| Cells found, but no network to register on | a pause of **60 s**, or **20 s** with the fast search on (timer 0x1F, the byte A8EFA815) | A0DA769C, A0E3244A, A0D444AE |
| Fast search | a setting of the user's: bit 1 of the network byte in EEPROM block 5070 set means off (`EE_IsPowerSaveNetworkSearch`). Off in the EL71 and the S75 dumps used here (A8EFA814 = 1E 3C in the running EL71) | A0940C6C, A0935F86, A0D443AA |
| Lists of refused areas | both cleared every **43200 s** (12 h), counted from the start or the SIM's removal | A0D4345A, A0D434B0 |
| Known channels | the channel list of the present network is written to EEPROM block 0x13A2 (0x98 bytes) at radio off, and the next start looks there first | A0E3A59C, A0E3B014, A0E3B0C8 |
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

## Registration for packet data

GMM in EL71 v45. How often it asks and what ends an attach is in
[gsm-l1.md](gsm-l1.md#gprs-attach-and-pdp-retries-on-el71). *Status* is the update status of TS 24.008,
as the SIM keeps it.

### Another cell

After each cell selection MM hands the cell to GMM (A0DA3208, A0D866AC).

| Registered, and the new cell | What the stock does | Addresses |
|---|---|---|
| is in another routing area | status "not updated" and stored on the SIM, foreign TLLI, T3302 stopped, attempts counted anew, ROUTING AREA UPDATE REQUEST | A0E095A0, A0E0A4D4, A0E075F8 |
| is in the same area, but an update is due or the status isn't "updated" | an update, the attempts not anew | A0E095A0 |
| is in the same area, READY timer running, or the network asked for cell notification | an LLC frame (cell update) | A0E08366 |
| is in the same area, READY timer not running | nothing | A0E095A0 |
| belongs to another network | as above; the negotiated T3302 is forgotten too | A0E095A0 |

| During | another routing area | another cell of it | Addresses |
|---|---|---|---|
| a routing area update | the procedure from the start, with the foreign TLLI | an LLC frame while T3330 runs | A0D87068 |
| an attach | the procedure from the start | an LLC frame while T3310 runs | A0EF42BE |

A circuit connection that excludes packet data stops all this until it ends (substate 2).

### The update

| Subject | What the stock does | Addresses |
|---|---|---|
| LLC | suspended with the request, resumed only when an update was accepted | A0E0822C, A0E08270, A0D86CB0 |
| Request | type, follow-on, the packet key's sequence number, old area, P-TMSI signature if there is one, READY timer if set, TMSI status in a combined one without TMSI, capabilities, PDP context status always | A0E08B30 |
| COMPLETE | only when the accept brought a P-TMSI or a TMSI. An attach accept without either is followed by a cell update in READY | A0E084DA |
| Fifth failure | T3302, status "not updated" and stored, foreign TLLI, MM told if it was combined. **The phone stays registered** | A0D86A2A |
| Causes 13 and 15 | status "roaming not allowed" and stored, the area goes to the roaming list, MM told. The phone stays registered | A0D86B14, table A0D86B60 |
| Causes 48 to 63 | a failure; the next try in another cell at once | A0D86AA8 |
| Cause 8 in a combined update | MM told, detached; in any other a failure. FW89 ends packet service in both, as TS 24.008 4.7.5.1.4 asks | A0D86B14 |
| Equivalent networks | from the accept; none clears them. A reject clears them except with causes 12, 14 and 15 | A0E08412, A0E085B8, A0D86B14 |
| Contexts missing in the accept's PDP context status | ended | A0E23B62 |
| T3312 without service | the update is made up for later | A0E09ADE |

### For calls and data together

In network mode of operation I one procedure registers the phone for both.

| Subject | What the stock does | Addresses |
|---|---|---|
| Attach type | combined in mode I when MM isn't registered, no circuit connection; else GPRS only | A0D86054 |
| Update type | combined in mode I, with IMSI attach unless GMM has registered MM already; a periodic one is periodic, but combined with IMSI attach when MM isn't registered | A0D86092, A0D860C6 |
| MM's own update | left out in mode I while GMM can do it, unless GMM failed in this very cell; T3212 too, for the periodic routing area update stands for it | A0D42E4C, A0D86418, A0E385E4 |
| Both accepted (attach result 3, update result 1) | MM is registered: T3212 and T3211 stop; the accept's TMSI is taken, its IMSI deletes the TMSI | A0E08412, A0E31C7E |
| Accepted for data only, cause 2 | the SIM is invalid for calls, data goes on | A0E31C7E |
| Accepted for data only, causes 16, 17, 22 | combined updates with IMSI attach after T3311; after the fifth failure none until T3302, and MM updates itself | A0E09C34, A0D86A2A |
| Refused | MM takes causes 2, 3, 6, 8, 11, 12, 13 and 15 as from a LOCATION UPDATING REJECT | A0E31C7E, A0D86B14 |
| Detach by the network with cause 2 | the SIM is invalid for calls, data goes on; an IMSI detach is answered with a combined update | A0E091E0 |
| Detach by the phone | combined in mode I when GMM registered MM | A0D86194 |

FW89 differs in one point: MM waits 30 s for GMM, not through all five attempts.

### On the SIM

| File | Content | Written | Addresses |
|---|---|---|---|
| EF-LOCIGPRS (6F53) | P-TMSI 0–3, signature 4–6, routing area 7–12, status 13; status 2 or above 3 is read as 3, area code 0000 as FFFE | after an accept, a P-TMSI reallocation, a lost registration, a fifth failure, a move to another area, causes 13 and 15 | A0D86228, A0EF3AF6, A0D86246 |
| EF-KcGPRS (6F52) | Kc 0–7, sequence number 8, 7 for none | after an authentication, and with a deleted identity | A0D86228, A0D86246 |

The packet key is separate from the circuit one in EF-Kc. Neither file is written on a card that
hasn't got both.

### The end of a session

* The phone ends a PDP context with DEACTIVATE PDP CONTEXT REQUEST (A0D94038) and waits 8 s for the
  answer (T3390). It repeats the request on each expiry, five sends in all (A0D99354). While GMM is not
  registered normally it waits for that and then repeats. After the fifth expiry the context is freed as
  if the network had answered.
* While it waits (A0D96EEC), four things end it: the accept, SM STATUS 81 or 98, and the network's own
  deactivation request, which is answered. Everything else is ignored, a modification too (A0D983FA).

FW89 does the same (`sm-deactivate.patch`). The interface goes down with the first request. FW89 has no
command that ends a single session: the phone ends one that it cannot use, and switching packet data off
detaches.

### A change of a running session

MODIFY PDP CONTEXT REQUEST (type 0x48, table A1009640) in an active context, A0D95FE6:

| The request | Answer | Addresses |
|---|---|---|
| is short or has a bad element | SM STATUS 96 | A0D946B8 |
| names LLC SAPI 0 or one that isn't 3, 5, 9 or 11 | the phone ends the context with cause 37 | A0D3EE02 |
| offers a quality below the minimum the application asked for | the same | A0D3EECA |
| else | MODIFY PDP CONTEXT ACCEPT (0x49, table A10094EC) first, then quality, SAPI, radio priority and address are stored and the user plane is told | A0D3EAC4 |
| comes in a state without the context | SM STATUS 81 (unknown context) or 98 | A0D946B8 |

FW89 does the same (`sm-modify.patch`, `modem-pdp-modify.patch`). It never asks for a minimum quality,
so it takes any. SNDCP goes on with the new SAPI and that SAPI's default frame sizes, and a new IPv4
address goes to the interface.

### A circuit connection and packet data

The phone does one at a time (class B). RR ends a packet transfer or access as soon as it wants a
circuit channel. When the link is up (A0E3CD20) it tells MM, sends CLASSMARK CHANGE if the cell allows
the early one, and then the suspension (A0E10B8A):

* GPRS SUSPENSION REQUEST (type 0x34, A0E10AF6) goes out only when GMM is registered. It holds the TLLI
  for the serving area, the stored routing area and a cause. The table A1009F01 turns the establishment's
  cause into the message's:

  | Connection for | Cause |
  |---|---|
  | location updating | 1 |
  | an SMS | 2 |
  | another service on an SDCCH (USSD) | 3 |
  | the answer to a page | 5 |
  | everything else: calls, emergency calls, re-establishment | 0 |

* Only a CHANNEL RELEASE whose GPRS Resumption element has the ACK bit counts as resumed (A0E3BA24,
  A0E10BE4). Without the element, without the bit or after a local release, GMM starts a routing area
  update when the connection is over (A0E09794).

FW89 does the same (`mobile-packet-suspend.patch`, `rlcmac-leave-channel.patch`,
`port/inproc/l23_gprs_area.c`).

### Messages that change or end a transfer

A0D8C628 takes the PACCH's control blocks during a transfer. TFI and USF belong to other phones as soon as the
network has given them away, so none of these is left out:

| Message | What the stock does | Addresses |
|---|---|---|
| PACKET UPLINK or DOWNLINK ASSIGNMENT, PACKET TIMESLOT RECONFIGURE | decoded as a whole, checked, and given to layer 1 with its start | A0E0E622, A0D90FDC, A0D90EE4, A0D910F8, A0D8DBCE, A0E0E23C |
| an uplink assignment without timeslots | the running uplink TBF keeps its timeslots and USFs | A0E0E622 |
| a TFI left out | a running TBF keeps its own. Without a running one, the downlink TBF of a downlink assignment ends, otherwise both end | A0D8DBCE |
| no timeslot | a downlink assignment is ignored; a reconfigure ends both TBFs | A0E0E622 |
| carriers it can't work out, or of several bands | both TBFs end | A0E0E622 |
| carriers other than those of a TBF that goes on in the other direction | ignored | A0D8DBCE |
| CONTROL_ACK of a downlink assignment | 1: a new TBF. 0: the running one goes on, with its window, also after its last block: the network has missed the final acknowledgement (TS 44.060, 11.2.7) | A0E0F394, A0E1EB7E |
| PACKET TBF RELEASE | the named directions end. An uplink TBF released normally ends after the LLC frame that is being sent | A0E0EE74, A0E0EA90 |
| PACKET PDCH RELEASE | the timeslots that aren't named are taken away; a TBF without one ends | A0E0EEFE |
| PACKET ACCESS REJECT | only for an uplink TBF that is asked for: the request ends, and the next waits for the message's time | A0E0F0CC, A0D8DA9C |

The carriers come in four codings (A0E11AE2, A0D3ADE0): an ARFCN; the number of a list, 14 for the one of SYSTEM
INFORMATION 13 (its change mark must fit), 15 for the last assignment's, IMMEDIATE ASSIGNMENT included; a choice
from the cell's channels, as a bit map or as the indexes left out (A0D3ACB4); the channels themselves
(A0D3AF9C). MAIO must be below their number.

ARFCN 0 has two places. In the cell's channels, which a bit map or an index counts, it is the last one (TS 44.018,
10.5.2.21; TS 44.060, 12.10a; A0D3AD10). In the hopping list made from them it is the first, because MAI 0 is the
lowest ARFCN (TS 45.002, 6.2.3). The stock moves it there for every coding:

| Assignment | Addresses |
|---|---|
| ASSIGNMENT and HANDOVER COMMAND, mobile allocation | A0DAE3C8, A0DB140C |
| the same, frequency list or channel sequence: ascending as it is | A0DAE436, A0DAE488, A0DB11B4 |
| IMMEDIATE ASSIGNMENT | A0D3AE58 |
| the CBCH | A0D450EE |
| packet, from the cell's channels | A0D3ADE0, A0D3ACB4, A0D3AD4A |
| packet, the channels themselves: ascending as they are | A0D3AF9C |

Layer 1 takes the list as it is, cyclic with FN + MAIO (A0B1A062) or by the hopping table (A0B1A1FC); A0B1A392
stores it. FW89's lists have the same order (`mobile-hopping-order.patch`, `modem-gprs-in-mobile.patch`,
`port/inproc/l23_packet_carriers.c`).

When a window of 64 blocks is full, or the last block has gone out, 5 s without an acknowledgement (T3182,
A0E1F220) end the TBFs of both directions (A0EFED7A). There the stock also counts N3102: PAN_MAX at the start (A0E1EBEE),
PAN_INC more for each acknowledgement that moves the window (A0E1EC20), PAN_DEC less at each end of T3182
(A0E1FF46). It is off without the three values or with PAN_INC or PAN_DEC at 0 (A0E132C6, A0E1DE94). At 0 the end is reported with cause 8 instead of 7 (A0EFED32, A0EFECDC). GRR notes it
(A0D8C954, A0E0EA90, flag A8F256F0), and after the release it selects another cell as after a lost one (A0D8C2F4,
A0E0B8F0, A0E0B86C), if flag A8F2380F allows it. That flag is probably RANDOM_ACCESS_RETRY; not proven, and FW89 has no such condition. TS 44.060,
9.3.3.2 and 9.4.2 say the same, and TS 45.008, 10.1.3.1 puts it above the network's own cell control.

A downlink TBF taken up again after its last block starts T3190 (5 s). The stock leaves T3192 running with it; TS
44.060, table 13.1 stops it.

FW89 does the same, but stops T3192 (`rlcmac-assignment-in-transfer.patch`, `rlcmac-finished-downlink.patch`,
`rlcmac-timeslot-reconfigure.patch`, `rlcmac-network-release.patch`, `rlcmac-access-reject.patch`,
`rlcmac-window-stall.patch`, `rlcmac-n3102.patch`, `port/inproc/l23_packet_carriers.c`), with one timeslot: an assignment that needs two ends the
TBF it is for, a running uplink one's with the downlink TBF. A change mark is compared with the SYSTEM
INFORMATION 13 last read.

## Calls

What ends a call with an announcement is in [gsm-call.md](gsm-call.md#disconnect-with-an-announcement).

| Subject | What the stock does | Addresses |
|---|---|---|
| T310 | **30 s** from CALL PROCEEDING to ALERTING, not started when the last progress description is 1, 2 or 64 (the network's own tones); PROGRESS stops it | A0EFFEAC, A0E2A4C8, A0F002F6, A0F0058A |
| END by the user | the call is over for the user with the DISCONNECT; the next SETUP doesn't wait for the network's RELEASE | A0E2B0E0, A0E06966, A0EF2CD8, A0D9D9C4 |
| A refused offer | its entry is freed with the RELEASE COMPLETE that refuses it | A0CE6802, A0D36452, A0E2D260 |
| MODIFY from the network | handed to the call process; the call stays active and nothing is sent. The builder of a MODIFY REJECT has no caller | A0E2A7DE, A0E2CDF4 |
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
