# Stock call control on EL71

What the stock does around calls: DTMF, hold and conference notifications, signalling blocks,
emergency numbers, the SMS transaction and the display without a registration.

EL71 v45, Ghidra. Function names below describe the observed
actions. The CCALA traces at the end of each function identify the events.

| Address | Descriptive name | Evidence |
|---|---|---|
| A09BE28C | `ccala_send_dtmf_started` | A0930C4E posts 0x6006. The trace at A09BE4F8 names `M_MSMDTMF_SEND_START_ICNF` and `E_CCAL_ICNF_STARTED`. |
| A09BE2B4 | `ccala_send_dtmf_ok` | Sends 0x61A8 to 0x406B, then 0x6005 with result 0 through A0930C4E. Trace A0C52208 names success. |
| A09BE2F6 | `ccala_send_dtmf_error` | Sends 0x61A9 to 0x406B, then 0x6005 with result 1 through A0930C4E. Trace A0C52258 names error. Both final results carry the unknown cause. |
| A09BE700 | `ccala_indicate_call_on_hold` | A0904EFE receives the call number and 5. A0930D66 sends 0x600D with the call number and notification 0x12. Trace A0C52588 identifies `E_SSN_CALL_ON_HOLD`. |

A keypad request alone cannot establish that the network accepted a tone.
Check start and completion separately and keep a rejection distinct from
both. The hold notification identifies one call. These traces do not
establish how the peer hears a tone or whether the MSC supports hold.

## Dedicated signalling blocks

The EL71 traffic-channel trace in [DSP fact 36](gsm-l1-dsp.md)
shows one uplink SACCH buffer per 104 frames. A0A75E16
(`dsp_write_sacch_block`) copies 12 words
to F6001252 plus 24 times the buffer index through the copy thunk to
A058C07C. Index zero corresponds to DSP word 0x129. A0A75E06
(`dsp_write_facch_block`) copies
12 words to F600123A, the FACCH buffer at DSP word 0x11D. A0BAE0C2
calls that FACCH writer and conditionally triggers the DSP via A0A74F5E
(`dsp_trigger_facch`, word 0x11C set to one).

This establishes the DSP buffer boundary. It does not identify the stock
software queue depth. In FW89, layer23 can submit a new LAPDm block
before the next SACCH opportunity, including signalling while a
measurement report is pending.

### Traffic-channel SACCH header and SAPI 3

The EL71 task entry at A0C7E334 points to A0BAE506
(`l1_submit_sacch_with_power_and_ta`). This Thumb
routine obtains the selected block via A0C1C910 (thunk to A0CE8DC4).
It fills byte 0 from A0B1EBDA and byte 1 from the current dedicated
context at [A8EF4440] + 0x13E. At A0BAE532 it calls A0A75E16 for
buffer index zero. The routine applies the same header to all LAPDm
frame types.

* A0B1EBDA (`l1_applied_power_level`) reads A8F1D5C1. A0B1EC72 sets this to the power level
  obtained from the band table A0C82D06, after masking the requested
  level to five bits. It propagates that level via A0DAD7DC.
* A0B1ED44 applies timing advance up to 63 and calls A0DAD7C8
  (`l1_set_context_timing_advance`),
  which sets +0x13E in the linked dedicated contexts. The value
  0x7F skips the update.
* A0D43F06 (`gsm_layer2_init`) starts GSM_LAYER2 and calls A0DA56E2 for SAPI 0
  (A8EFA6B8) and 3 (A8EFA74C). A0D440AA routes the latter's
  descriptor A8EA3F1C to the A8EA3F00 SACCH selector when A8EFA6AC
  is 1. A0DA5ECC then reserves two bytes ahead of its LAPDm header.
  A0E35BA4 (`lapdm_encode_header`) encodes the SAPI in bits 2 through 4 of the address byte.
  A0CE8DC4 advances A8EFA778 modulo eight for this descriptor and
  returns the selector to the default A8EA3F04. The modulo-eight
  counter alone gives no evidence of a queue of eight payloads.

### Waiting and conference notifications

Both supplementary-service notifications carry the call number. EL71
A09BE6A6 (`ccala_indicate_moc_waiting`) calls A0904EFE with that number
and 2 and posts 0x600D with notification 3. Trace A0C52538 identifies
`E_SSN_MOC_IS_WAITING`. This is an outgoing call waiting at its
destination. A09BE7B8 (`ccala_indicate_call_in_mpty`) uses 8 and
notification 0x14. Its trace A0C52624 identifies `E_SSN_CALL_IN_MPTY`.
These indications cannot substitute for a second incoming SETUP or a
network confirmation of a conference request.

### DISCONNECT with an announcement

From the code of EL71 v45, not seen on a network.

| Address | Name | What it does |
|---|---|---|
| A0F0033A | `cc_handle_disconnect` | Reads cause and progress. With progress description 8 it stops the call's timer, starts no other, and enters call state 12 (disconnect indication). Otherwise, or after the phone's own DISCONNECT (state 11), it sends RELEASE. |
| A0D9DE98 | `ccala_on_disconnect` | With description 8 and a speech channel (A0D9DA84) it keeps the cause as the call's release cause and connects the voice channel (A0D9DB10), also before the call was answered. It requests RELEASE at once for a call without a speech channel, on hold, in a conference or of the automatic redial. |
| A0E2A9DA | `cc_send_release_after_disconnect` | The user's End in that state: RELEASE and its timer. |
| A0EF2CD8 | `cc_release_disconnecting_calls` | Called for a new call (A0E06966): releases every call left in that state. |

So the announcement lasts until the user ends the call or the network releases it.

### Emergency number recognition

EL71 `ccala_check_exact_112_and_notify` at A09C1E0A gets the dialled
number through A0CE605A and A09375D4, unpacks the number and compares
the whole result at A09C1E32 with the digits 112 at A09C20D0. A match
sets bit 3 at A8EB7A0A and bit 16 at A8EB829C, clears A8EB7A14 and
calls A0CE58D0 with zero. Both paths notify 0x4211 with 0x6023.
This is the special case for 112.

The general EL71 v45 path is `ccala_classify_emergency_setup` at
A09C1E8A. It unpacks the dialled number and at A09C1EB4 calls
`ccala_match_emergency_number` (A09C19E2) with the exact-match flag
set. A09C1978 `ccala_match_default_emergency` compares the entire
decoded number and copies the fourth byte as the service category.
It has a separate prefix mode for other callers.

* A0CCB09E `sim_get_card_state` reads A8E00A0B. For 0, 1, 2, 14 and 15 the eight
  entries at A0C52945 decode to 000, 08, 110, 112, 118, 119, 911 and
  999. This branch bypasses the SIM list. A0CCB0C6
  `sim_init_card_state` starts in state 0. A0CC9F00
  `sim_enter_card_state` saves the old state and dispatches through
  A0FEB9C8. A0CCA138 resets the file buffers and enters state 1.
  A0CCA1D0 enters state 2 on event 8 or 3 on 0x2B. State 14
  (A0CCAD2E `sim_power_off_error_14`) and 15 (A0CCAD5C
  `sim_power_off_error_16`) signal errors 14 and 16 respectively
  and call SIMDD_PowerOffCar. The PIN and unblock paths are separate.
  State 8 at A0CCAA64 takes command 0x20 and enters state 9 on
  exhaustion of the low retry nibble at A8EA4970. A0CCAC16 handles
  state 9 with command 0x2C and enters 14 when the high nibble is
  also exhausted. Neither PIN entry nor unblock selects the eight
  defaults. This selection alone does not establish when the UI or
  mobility manager allows a call.
* Other states use the two records at A0C52934 (112 and 911), then
  check bit 10 of A8EA496C. When set, A0CEA1A6 and A0CEA794 supply
  the buffer and length for SIM file index 30. The table at A0FED3CC
  identifies EF-ECC (6FB7), maximum 15 bytes at A8EA4464. A0CE9C58
  fills the buffer with FF. State 6 in A0CEAE50 requests the file
  via A0CEAE08. A0CEA83E sets the availability bit.
* A09C1914 `ccala_match_bcd_emergency_list` takes the number of complete
  three-byte SIM records. The decoder at A09C8FA8 consumes the low
  nibble first. If no entry matches, both branches check EELITE block
  0x4A at A09C1A84 as two records of two bytes each. Read-only
  inspection of the EL71 v45 and S75 v40 donor images found a four-byte
  version-zero block on both, including the inline NSG layout.
* A match at setup sets bit 3 at A8EB7A0A, sets A8EB829C to 0x10000
  and passes the category to A0CE58D0. No emergency call was placed
  during this static analysis.

[ETSI TS 122 101, page 31](https://www.etsi.org/deliver/etsi_TS/122100_122199/122101/19.03.00_60/ts_122101v190300p.pdf#page=31)
requires both 112 and 911 in the device. The pinned Layer23
`mnccms.c` selects emergency setup via the internal token `emerg`.
Only convert at the MNCC boundary so the user still sees the digits.

### Conference request lifecycle

EL71 identifies the multiparty service as CRSS 8. A09BDD10
(`ccala_send_mpty_started`, trace A09BE00C) posts 0x6011 with service
8 when the request starts. A09BDD40 (`ccala_send_mpty_error`, trace
A0C51EA8) sends 0x6198 to 0x406B, then posts 0x600C with service 8
and result 1. A09BDD88 (`ccala_send_mpty_ok`, trace A0C51F0C) uses
0x6199 and the same 0x600C with result 0. This supports keeping a
pending request distinct from a confirmed conference. The service
number here is internal to CCALA. Layer23 uses the BuildMPTY operation
defined by its GSM 04.80 header on the network.

### Multipart SMS table

EL71 A09CBD48 (`NewConcatTableEntryObject`) initializes the entry,
including a zero count at offset 0x12 and a null pointer at 0x14.
A09CBDFE (`DestroyConcatTableEntryObject`) traces destruction of a
non-null entry. Both identify the EMS concatenation table in their
trace strings at A09CBF6C and A09CBF90. A09D28BE iterates the count
and reads two-byte record identifiers through that pointer, skipping
0xFFF4. These facts do not determine whether a repeated segment with
a new service-centre timestamp belongs to the same message.

### Emergency setup without a subscriber

EL71 A09300FA calls A09C1AC0, an exact-match wrapper around A09C19E2.
On a match with flag 0x10 set and bit 0 clear, it forwards the category
to A09300EA `ccala_request_emergency_category`. A09303B0
`ccala_request_emergency` is the category-zero entry used at A0958B52.
Both supply the caller CEPID to A09C0BA0 `ccala_start_emergency`.
That function requires A8EB7A18 clear, stores the category through
A0CE58D0 `cc_set_emergency_category`, allocates a call via A0CE58E8,
sets flag 8 and sends 0x6014 to 0x4211 without a called-party number.
No separate network list is consulted by this exact-match path.

The pinned Layer23 sources implement this distinction in
`mnccms.c` and `gsm48_cc.c`. An emergency request has no called-party
IE. The MM table in `gsm48_mm.c` accepts MMCC EST in MM idle, NO IMSI
and rejects ordinary setup there. Without a valid SIM the request uses
the IMEI by default. `gsm48_rr.c` still checks the selected cell,
camp state, SI3 and access barring. This source trace cannot establish
whether an absent card reaches camp on either board, or whether an
operator will accept the request. There was no radio test.

## Lists of calls

EL71. The stock keeps dialled, missed and received calls in storages 7, 8 and 9, with an order table
of 38 entries (`A099E482`).

- A number that is there already moves to the top and is counted instead of standing twice (`A0A85062`,
  `A0A85430`).
- A record says how the call ended: missed, busy, rejected, released, connected or interrupted
  (`A08FEAE0`, `A08FEEF4`). A call that the user rejected goes to the received ones, not to the missed.
- Each missed call has a mark beside its number and time in the EEPROM, read back with the list at a start
  (`PBAL_LoadCallRecordsStep`, `A099CC66`; `PBAL_ReadCallRecordFlagFromEe`, `A099D480`). The idle screen's
  event list has only marked calls (`UDIAL_AppList_MCall_CheckElement`, `A05D9E50`) and counts them
  (`IdleUI_CountUnhandledEntries`, `A066ED08`), so the mark means that the user hasn't seen the call
  (inferred from this use). FW89 keeps this in `/data` instead ([../ui/README.md](../ui/README.md#missed)).
- A dial isn't checked for a registration before it gets its call entry
  (`MSMAL_TNH_ProcessDialRequest`, `A09C0436`), and the record is written when the entry ends
  (`CallRecords_StoreFinishedCall`, `A08FEEF4`): a call without a network is most likely among the dialled
  ones (inferred). One that fixed dialling refuses ends before the entry starts and leaves no record.
- The green key on the idle screen opens the lists (`CruiList_Open`, `A0802200`, from the idle screen's key
  handler `A0672002`, case 5). Their options menu has eight rows (`A0A8CCC8`).

## A second outgoing call

EL71. The menu of an active call has an entry that opens an empty dial input (`DialInput_OpenEmpty`, from
`CallUI_ActiveCall_OnMenuKey`, `A0666DEA`); the request then goes the way of any other
(`CCALA_StartOutgoingCall`, `A09C0B60`), which refuses only while another dial is pending. Swap
(`CCAL_SwapCalls`), join (`CallUI_JoinConference`) and hang up are in the same menu. When a call ends and
one is still held, with none active or being dialled, `CallUI_OnCallReleased` (`A05BCE5A`) asks *Return to
held call?* (text 0x2F8, `CallUI_AskReturnToHeldCall`, `A0663E86`).

## Pauses in a number

EL71. A pause is a `+` inside the number (BCD nibble 0xC; the digits' table `0123456789*#+BC`, `A09C8FD8`), and
there may be several. The number editor puts it in (`NumEdit_EnterPause`, `A06646A8`).

- `ccala_parse_dial_string` (`A09C1B46`) dials what stands before the first one
  (`PhoneNumber_FindDtmfSeparator`, `A0937A38`), and the fixed dialling list is asked for that part
  (`ccala_start_fdn_lookup`, `A09C2062`).
- The rest is kept with the call (`CC_SetEntryDialSuffix`, `A0CE5CF8`) and handed out only once the call is
  active (`cc_take_pending_dtmf_digits`, `A0D3654C`, state 4), through `CCALA_DtmfQueueDigits` (`A0D9E446`).
- Each `+` is a wait of 3 s, any other character a tone after the one before it is done
  (`CCALA_DtmfSendDigitOrPause`, `A0D9E334`).
- The vCard import keeps only `0123456789*#+?` of a number (`IrMCConv_SetPhoneField`, `A09D86E2`): of
  `5550100p12` and `5550100,12` it makes `555010012`. FW89 reads both as a pause.

## Automatic answer

EL71. It is a setting of the *Headset* and *Car Kit* profiles (menus `A07DADAA`, `A07DADA0`; toggle
`A064119C`), off from the factory.

- Only a **wired** accessory answers (`A065E840` compares the transport with 2). The object that is
  created for a wired one has that transport (`WAC_Create`, `A066313C`), a Bluetooth one has 0
  (`BAC_Create`, `A0659A8A`).
- The timer runs 0x94F ticks, 11.0 s, from the incoming call (`A065E5EA`). It stops when the call changes
  and isn't started when the ring tones are off.
- Then the call is answered as with the key (`CCALA_AnswerCall`, from `A065E622`), and an information tone
  (sound 0x25) plays 0.25 s later.

## SMS transaction release on EL71

Ghidra on EL71 v45 identifies the four GBS processes by their creation
strings and callback addresses. The terminating control process
`SMS_CPT_SM` (4071) dispatches at A0D9ECC4, its relay `SMS_RLT_SM`
(4072) at A0D9F968. The originating pair `SMS_CPO_SM` (4074) and
`SMS_RLO_SM` (4075) dispatch at A0D9EC34 and A0D9F8DC.

* A0D43B86 `sms_decode_cp_type` maps CP types 01, 04 and 10 hex to
  internal indices 0, 1 and 2. A0E3568C `sms_encode_cp` reverses this.
  A0E2E110 forwards a valid initial CP-DATA to 4072 and calls
  A0E2DFB8 `sms_cpt_send_cp_ack` with the transaction identifier.
* A0E30704 `sms_rlt_receive_data` saves the RP reference in A8F4F2D0
  and forwards the message to 4073. A0E307A6 `sms_rlt_send_report`
  reuses the reference. A0E355A4 `sms_encode_mobile_rp` emits type 02
  on success or 04 with a cause on error. After encoding, the relay
  posts event 103 then one event 100 to 4071. It returns to state 0.
* Event 103 at A0E2E2A4 sends the response via A0E2E522 and enters state 2.
  A0E2E2C8 `sms_cpt_receive_while_waiting_ack` stops the timer at
  A0E2E4F2 and returns to state 1 on a valid CP-ACK with matching TI.
  State 1 handles release event 100 at A0E2E288. A0E2E4FC
  `sms_cpt_request_release` calls A0DA36C0 once and enters state 3.
  On the circuit path A0D9EBC0 `sms_send_mm_release` posts one message
  20000002 hex to the MM process 4064.

The `osmocom.sms_rp` host test uses the patched phone handler, CP and RP
state machines, transaction list and event loop. Its simulated MM peer
checks CP-ACK, RP reference, error causes, one release and an empty
transaction list. It covers incoming success, a full store, unsupported
data, outgoing success and outgoing rejection.

### Matching the RP reference

EL71 A0D43C68 `sms_decode_network_rp_header` maps network types 1, 3
and 5 (RP-DATA, RP-ACK and RP-ERROR) to indices 0, 2 and 3 and reads
the next byte as RP-MR. A0E30304 `sms_rlo_receive_state1_report` and
A0E30314 `sms_rlo_receive_state2_report` compare it with A8F4F158.
On mismatch the relay ignores RP-ERROR. For RP-DATA or RP-ACK it
calls A0E2FE84 `sms_rlo_send_rp_error` with the **received** reference
and cause 51 hex. That posts event 103 to the originating CP process.
Neither mismatch takes the completion branch, which cancels the timer
at A0E30576 and posts event 105 to 4076.

The phone adapter must check the reference after CP-ACK and before
passing an originating transaction's report to the upstream relay.
The latter goes idle on receipt of RP-ACK or RP-ERROR. A reply about
another reference must leave the pending submission and timer intact.

`osmocom.sms_rp` checks this with RP-MR 23 in flight. The test injects
RP-ERROR, RP-ACK and RP-DATA for 22, verifies the CP acknowledgements
and exact RP-ERROR frames, and checks the unchanged relay expiry.
It finishes with the correct RP-ACK, a matching rejection, an MM error
or an MM release. Each leaves the transaction list empty and permits
the next submission.

## Without a registration (stock EL71 v45, emulator)

The stock EL71 v45 ran in the emulator on its built-in cell 001-01, with a virtual SIM of
operator 262-01 whose EF_FPLMN (3F00/7F20/6F7B) lists 001-01, so the cell is camped on but may
not be registered on:

- The idle screen's operator line reads "Network search", not the cell's name. The bars show the
  camp's level and the left softkey is "Info".
- 123 and Send show a popup "Netw. blocked" with the number, then "Save number to phonebook?".
  No call screen comes up.
- With no SIM the idle screen says "Please insert your SIM card!" and the left softkey is "SOS".
  No operator is shown.
- Registered, the line reads "CC 001 NC 01" and the softkeys are Inbox and My menu.

The English language pack in the fullflash also has "Registering with network", "Limited
service", "Permitted network not found", "Network access blocked locally", "No service",
"Netw. rejected" and "Emergency call" (file offsets 0x15c2600-0x15c2a00); "Network search" is at
0x15c1b07. FW89 follows the stock: on a camp without a registration the idle screen names the
state, not the cell ([../ui/README.md](../ui/README.md), "Status bar").
