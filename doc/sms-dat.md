# SMS storage: SMS.dat and the SIM

The stock's mailbox file as FW89 reads and writes it, delivery reports, SIM messages, Copy to SIM,
and how an incoming text is acknowledged. Sending and limits are in [gsm.md](gsm.md#messages).

FW89 opens `/data/System/SMS/SMS.dat`, which on EL71 v45 and S75 v40 is `/System/SMS/SMS.dat` on
FFS_0. Copies from an S66 and a CX70 v56 have the same shape.

## Record layout

The [Siemens SMS parser at 489458d](https://github.com/siemens-mobile-hacks/siemens-sms-parser/blob/489458d64/sms-parser.js)
by Konstantin Pereiaslov (MIT) describes the markers, folder flags and PDU. FW89 implements them
independently in C, with SieGSM for TS 23.038 text; no parser code or phone data is bundled.

The file is 17,802 bytes: two FF bytes, then 100 slots of 178 bytes. An occupied slot starts with
11 11 hex, then a status byte, a service-centre address and a DELIVER or SUBMIT TPDU. Unused bytes
are FF.

| Status | Meaning in the phone |
|---|---|
| 01 | Read inbox |
| 03 | Unread inbox |
| 05 | Submitted |
| 07 | Unsent, including drafts and interrupted sends |

Only erased slots, and 11 11 00 followed by FF throughout, are reused. Unknown, malformed or
unsupported records stay occupied and unchanged. Another file length or leading marker blocks
updates.

The service checks the mailbox's fingerprint before each edit. After an external change (Files,
OBEX, USB), marking read, deleting and sending fail until the index is rebuilt, by the next incoming
message (which is stored) or a restart. Reading fails only for a message whose own slot changed. The
message being sent keeps its id over the rebuild; the others get new ones.

## Editing and recovery

New text goes into a free slot. Marking read changes only the status. Deletion writes the
cleared-slot pattern seen on the S75. Changes use a complete temporary file and the safefile
recovery, so they need space for another copy of the mailbox. The whole file is in RAM only during
indexing and updates.

- Incoming records keep the network's service-centre address; locally encoded ones carry the address
  type with no digits. Incoming timestamps use UTC; SUBMIT has none.
- Order, time and error information is in optional checksummed `/data/fw89var/sms/NN.idx` files
  matched to the slot contents. Losing one loses only that.
- `untold` beside them has the parts of long messages that wait for their notice ([gsm.md](gsm.md#messages)).
- Older `NN.msg` files stay separate, and can be read, marked read and deleted.
- The stock's unsent records show as failed. Nothing is resubmitted automatically.

Every well-formed incoming message is stored, except those that `sms_sort.c` sorts out (below),
because a service centre takes a refusal as final. The slot keeps the TPDU as it came, whatever its
TP-PID or coding. Only the display is lossy:

- A UTF-16 surrogate pair becomes one UTF-8 character, also when the sender cut it between two
  parts; an unpaired one shows as U+FFFD. The fonts have no emoji: LVGL draws a box.
- An unknown GSM-7 extension code shows the default table's character (TS 23.038 6.2.1.1). National
  language tables are not applied.
- 8-bit data and compressed text (WAP push, port-addressed messages) show their ASCII characters and
  a dot for any other octet.
- The sender's semi-octets 10–14 show as * # a b c. A withheld sender and an empty text are shown as
  such. An alphanumeric sender can count a padding CR in the seven spare bits after its name, as
  seen in an E71 v37 mailbox. The display omits that CR and the record retains its original bytes.

Only a TPDU that ends inside a mandatory element is refused, with RP cause 111. Everything else is stored as
far as it goes, as in the stock: a text shorter than its length says, an address of more than 20 digits, a
damaged user data header, a status report that ends after its mandatory part. A text that is cut off is stored
with the length that is there, without half a character; one whose header is cut off has no text and is no
part of a long message. What a message is for decides over its text, as in the
[stock](hw/stock-sms-ussd.md) (`sms_sort.c`; test `telephony.sms_sort`):

- **Type 0** (TP-PID 40 hex) is acknowledged and dropped (TS 23.040 9.2.3.9).
- **Message waiting**, by the coding, the user data header or CPHS's special sender: the state of the
  four mailboxes (voice, fax, e-mail, other) goes to the SIM's EF-MWIS and CPHS file, if it has them,
  and to a notice on the screen. The text is stored only when the message asks for it. State read from
  the SIM at the start brings back the icon, without a notice or a sound. `fw89_sms_waiting()` gives it
  to apps. Line 2 isn't counted.
- **Class 0** is shown at once, over any screen, and stored nowhere; a later one takes its place.
  `fw89_sms_flash()` gives apps the last one.
- **Replace types** (TP-PID 41–47 and 5F hex) take the slot of the message with the same type and the
  same sender, unread again and with a new id. A long message is replaced whole; its own parts don't
  replace each other.
- Messages for application ports, WAP push and SIM data that no card takes are stored as they come.

When all slots are taken the network gets RP cause 22, "memory capacity exceeded", and holds
messages back. When a message can't be written for another reason, such as a full `/data`, it gets cause
111 and sends the message again; the user is told once until a message is saved again. After the next delete that frees a slot, or any delete from a completely full mailbox,
FW89 sends RP-SMMA once the phone is registered; a failed one is repeated once, 30 s later (TS
24.011's TRAM).

GSM-7 and UCS-2 texts are read, including alphanumeric originators. Complete, unambiguous
concatenations up to 2,047 UTF-8 bytes, which ten full parts of UCS-2 (670 letters) never exceed, show as
one message, and reading or deleting one affects all its slots. A list gets the first 480 bytes; the whole
text is read from the slots when it is shown, forwarded or copied (`fw89_sms_get_text()`), and only then
takes memory. Incomplete, ambiguous or larger groups stay separate, and the list has their parts together, in
reading order, in the place of the newest one. EMS attachments and formatting are not
shown. An outgoing multipart message uses one SUBMIT slot per part.

## Delivery reports

Each outgoing part carries its own TP-MR and the selected TP-SRR flag. A received SMS-STATUS-REPORT
takes a separate unread slot with the original TPDU. The display shows the recipient, the discharge
time, the reference (decimal) and TP-ST (hexadecimal): 00 means confirmed delivery, 20–3F ongoing
retries, 40–7F failure; other values are shown without claiming delivery. Optional user data stays in
the slot and isn't shown.

The stock has the option too: EL71v45 has per-message request and confirmation strings at A109A9A4,
A109B3A0 and A109B3D4, and a report display at A109B174. How it stores reports is unknown; the
storage above is FW89's own. Wire format:
[TS 23.040 §§9.2.2.3 and 9.2.3.15](https://www.etsi.org/deliver/etsi_ts/123000_123099/123040/05.03.00_60/ts_123040v050300p.pdf#page=61).

## Copy to SIM

FW89 takes a snapshot of a complete DELIVER or SUBMIT under the mailbox lock, following the links in
segment order and checking the file hash, part number and total. The copy keeps all 176 bytes after
each two-byte file marker. Pending sends, incomplete or ambiguous groups, `.msg` files and delivery
reports are excluded.

Layer 23 scans absolute records for status 00 until it has enough free slots; if there aren't
enough, nothing is written. A multipart copy rechecks each slot before writing, and each update must
pass a byte-for-byte readback before the next. Each SIM operation has a five-second timeout. Success
returns the first slot, counted from one. **A card change, timeout or readback failure can leave a
partial copy**: the original stays on the phone, and FW89 never erases or retries by itself. Check
the SIM before trying again.

The EL71v45 has Copy to SIM (A15C028E), Save to SIM (A15DA3CE), Move to SIM (A15E79AA) and a
full-card warning (A15C1A65). The labels don't show its write order or failure handling.

## SIM messages

FW89 reads DF TELECOM / EF-SMS (7F10/6F3C) by absolute record through layer 23's SIM queue: 1–254
records of 176 bytes. The virtual card has 20 (`qemu/hw/smartcard/gsm-sim.c`). The stock counts SMS on
the SIM (string at A15F08EA); its browser's behaviour is unknown.

The browser skips free slots. Reading never changes the status byte or saves the message in the
phone. It reads all slots before joining parts, since even the last can duplicate one; a failed read
or a changed count stops the scan. The snapshot (178 bytes per slot plus the index) lasts until the
screen closes. The matching is the mailbox's, with a limit of 480 UTF-8 bytes; the first part gives the slot
number, and any unread part makes the group unread. A read expires after five seconds and suspension cancels
it; a late callback can't overwrite the next request.

## SMS acknowledgement and MM release

An incoming text runs: CP-ACK, storage, RP-ACK with the original RP reference, the peer's CP-ACK,
then one MM release of SAPI 3 (`gsm411_mm_send`; `gsm411_trans_free` only cleans up).

The complete safefile replacement happens before RP-ACK. Buffered flash programming skips a buffer
whose words already match the chip, so empty slots cost little; changed buffers keep their geometry
and readback check. This doesn't allow skipping an erase because a read gave FF. The latency on a
phone hasn't been measured.

### Interruption during a segmented delivery

A lost link can leave a partial receive buffer in LAPDm. An accepted SABM clears it with the sequence
numbers; otherwise layer 3 would get the old prefix together with the retry and answer RP-ERROR 96.
An ignored SABM doesn't clear it. Test: `osmocom.lapd_suspend`.

After an interrupted delivery the network may open a new link after an earlier idle indication. A
two-way test must wait until the MSC marks the original rows sent, the last SAPI 3 link is released
and normal service is back, before it sends the reply; else the send can fail with error 21.

## Tests

- `ctest --test-dir build/host -R telephony.sms --output-on-failure` (targets `test_sms_store`,
  `test_sms_dat`): synthetic records for interrupted sends and recovery, a full mailbox, unknown
  slots, out-of-order parts, stale writes, malformed records, and both mailbox orders of
  `gsmnet_sms.py --multipart`. On private copies the codec decoded all occupied slots of an S75 (4)
  and an S66 (100).
- `python3 test/emu/sim_sms_test.py --board el71 --no-build [--copy|--multipart]`, also for the S75:
  a disposable virtual SIM with parts in reverse order in slots 2 and 4 and a text in slot 20. It
  compares every record after shutdown.
- `gsmnet_sms.py` ([gsm.md](gsm.md#how-the-checks-are-run)): delivery and RP-ACK over the network.

Whether the stock firmware accepts a mailbox FW89 edited has not been tested.
