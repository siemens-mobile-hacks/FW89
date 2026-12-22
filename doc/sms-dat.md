# Siemens SMS.dat in Messages

FW89 opens `/data/System/SMS/SMS.dat`. On EL71 v45 and S75 v40 this
is `/System/SMS/SMS.dat` on FFS_0. Read-only SieFFS extraction from
disposable images matched the independent node-sie-ffs reader byte for
byte. An S66 copy and a CX70 v56 copy used the same file shape.

## Record layout

The [Siemens SMS parser at 489458d](https://github.com/siemens-mobile-hacks/siemens-sms-parser/blob/489458d64/sms-parser.js)
by Konstantin Pereiaslov is MIT licensed. Its `SMSDatParser` and
`PDUDecoder` describe the on-disk markers, folder flags and GSM PDU.
FW89 independently implements those details in C using SieGSM for
TS 23.038 text. No parser code, scripts or phone data are bundled.

The observed file is 17,802 bytes. Two FF bytes precede 100 fixed slots
of 178 bytes. An occupied slot starts with 11 11 hex, then a status byte
and a service-centre address followed by a DELIVER or SUBMIT TPDU.
Unused bytes are FF.

| Status | Meaning in the phone |
|---|---|
| 01 | Read inbox |
| 03 | Unread inbox |
| 05 | Submitted |
| 07 | Unsent, including drafts and interrupted sends |

Only completely erased slots and 11 11 00 followed entirely by FF are
available for reuse. Unknown, malformed or unsupported records remain
occupied and are preserved verbatim. A different file length or leading
marker blocks updates. The service checks the mailbox fingerprint again
before edits. After an external change (Files, OBEX, USB) reading, deleting
and sending fail until the index is rebuilt: the next incoming message does
that and is stored, and a restart does too. The message being sent keeps its
id over the rebuild, the others get new ones.

## Editing and recovery

FW89 stores new text in a free stock slot. Marking read changes only the
status. Deletion uses the cleared-slot pattern seen on S75. Changes use
a complete temporary file and the usual safefile recovery, so they need
space for another copy of the mailbox. The entire file is held in RAM only
during initial indexing and updates. Reading one message fetches its slots.

Incoming records preserve the service centre address from the network.
Locally encoded records carry the address type with no SMSC digits. Incoming timestamps use UTC. SUBMIT
has no send timestamp. FW89 keeps ordering, time and error information in
optional checksummed `/data/fw89var/sms/NN.idx` files matched to the slot contents.
Losing a hint can lose this extra information. Existing v1 `NN.msg` files
stay separate and readable, including mark-read and delete. There is no
automatic migration or resubmission. Stock unsent records show as failed.

Every well-formed incoming message is stored, because a service centre
takes a refusal as final. The slot keeps the TPDU as it came, whatever its
TP-PID or coding, so the stock firmware reads it by its own rules. Only
the display is lossy:

- A UTF-16 surrogate pair (emoji) becomes one UTF-8 character, also when
  the sender cut it between two parts. An unpaired one shows as U+FFFD.
  FW89's fonts have no emoji: LVGL draws a box.
- An unknown GSM-7 extension code shows the default table's character
  (TS 23.038 6.2.1.1). National language tables are not applied.
- 8-bit data and compressed text (WAP push, port-addressed messages) show
  their ASCII characters and a dot for any other octet.
- The sender's semi-octets 10-14 show as * # a b c. A withheld sender and
  an empty text are shown as such.

"Replace short message" types (TP-PID 41-47 hex) are ordinary messages here
and replace nothing. Short message type 0 (40 hex) is acknowledged and
dropped (TS 23.040 9.2.3.9). A malformed TPDU gets RP cause 95.

When a message cannot be stored, the network gets RP cause 22, "memory
capacity exceeded", and holds messages back. After the next delete that
leaves a free slot FW89 sends RP-SMMA, once the phone is registered. A
delete from a completely full mailbox sends it too, since the refusal may
have been before the last start. A failed RP-SMMA is repeated once, 30 s
later (TS 24.011's TRAM).

GSM-7 and UCS-2 text can be read, including alphanumeric originators.
Complete, unambiguous concatenations up to 480 UTF-8 bytes display as one
message. Reading or deleting one affects every constituent slot. Missing
or ambiguous parts and larger groups stay separate. EMS attachments and
formatting are not rendered. Outgoing multipart messages use one SUBMIT slot per part.
The SIM browser reads individual card records separately.

Each outgoing part carries its own TP-MR and the selected TP-SRR flag.
A received SMS-STATUS-REPORT occupies a separate unread slot with the
original TPDU. The display uses the recipient, discharge time, decimal
reference and hexadecimal TP-ST. Only 00 means confirmed delivery.
Codes 20–3F indicate ongoing retries and 40–7F indicate failure.
Other values retain their exact code without claiming delivery.
Optional user data stays in the slot and is not displayed.

## Checks

Run `ctest --test-dir build/host -R telephony.sms --output-on-failure`
after building `test_sms_store` and `test_sms_dat`. Synthetic fixtures
cover interrupted send and file recovery, a full mailbox, unknown slots,
out-of-order concatenations, stale writes and malformed records.

The store test also exercises both mailbox orders from
`gsmnet_sms.py --multipart`. Its GSM-7 message ends the first part one
septet before capacity, keeping the escape and its extension together.
The UCS-2 reply splits after 66 characters. A fresh process opens each
mailbox and checks text, peer, state, unread flags and order without
resubmitting. This uses synthetic DELIVER TPDUs and a simulated submission
result. The paired network test still has to verify delivery and RP-ACK.

On disposable copies the codec decoded all four occupied slots on S75
and all 100 on S66. This counted slots without exporting text or numbers.
The upstream parser independently read synthetic FW89 incoming Cyrillic
and outgoing GSM-7 extension text and their folder flags. These are host
checks. They do not verify stock firmware accepting edits or real RF.

## Delivery report evidence

The EL71v45 Ghidra project contains separate per-message request and
confirmation strings at A109A9A4, A109B3A0 and A109B3D4. A109B174
identifies a delivery report display. This establishes the stock UI
option only. Report storage above is an FW89 decision. The wire format
comes from [TS 23.040 §§9.2.2.3 and 9.2.3.15](https://www.etsi.org/deliver/etsi_ts/123000_123099/123040/05.03.00_60/ts_123040v050300p.pdf#page=61).

## Copy to SIM

EL71v45 Ghidra contains Copy to SIM at A15C028E, Save to SIM at
A15DA3CE, Move to SIM at A15E79AA and a full-card warning at A15C1A65.
These labels do not establish stock write order or failure handling.

FW89 snapshots a complete SMS.dat DELIVER or SUBMIT under the mailbox
lock. It follows the links in segment order and checks the file hash,
part number and total for each record. The copy preserves all 176 bytes
after each two-byte file marker. Pending sends, incomplete or ambiguous
groups, legacy files and delivery reports are excluded.

Layer 23 scans absolute records for status 00 until it has enough free
slots. If space runs out, no UPDATE RECORD has been issued. A multipart
copy rechecks each selected slot before writing. Each update must pass
a byte-for-byte readback before the next part starts. Each SIM operation
has a five-second timeout. Success returns the first one-based slot.
A card change, timeout or readback failure can leave a partial copy.
The original remains on the phone. FW89 never erases or retries a
segment automatically. Check the SIM before trying again.

## SIM messages

The stock EL71v45 string at A15F08EA in Ghidra identifies a count of
SMS on the SIM. It does not establish the stock browser behaviour.
The virtual card model in `qemu/hw/smartcard/gsm-sim.c` defines 20
linear fixed records of 176 bytes at DF TELECOM / EF-SMS (7F10/6F3C).
FW89 requests absolute records through the existing Layer 23 SIM queue.
It uses the two-byte SMS.dat marker only in a temporary buffer so the
same decoder can read the returned 176 bytes.

The browser skips free slots. Reading a SIM message never changes the
status byte or saves the message in the phone mailbox. The NuttX port
passes the SELECT file size and stride to the matching read ticket.
The browser accepts 1–254 records of 176 bytes. It reads all slots
before joining parts, since even the last slot can duplicate a part.
A failed read or changed count stops the scan. A separate snapshot
holds 178 bytes per slot plus the index until the screen closes.

The phone and SIM indexes share the same matching and size checks.
Only complete, unique sets of up to 480 UTF-8 bytes appear together.
The first part supplies the displayed slot number. Any unread part
makes the group unread. Ambiguous and incomplete sets stay separate.
The SDK read ticket expires in five seconds. Suspension cancels the
read. A later callback cannot overwrite the next request.

Run `python test/emu/sim_sms_test.py --board el71 --no-build` and
repeat for S75. The test uses a disposable virtual SIM with synthetic
UCS-2 parts in reverse order in slots 2 and 4 and a separate text in
slot 20. It checks the raw slots, grouped order and end of the list,
then compares every record with the original after shutdown.

## SMS acknowledgement and MM release

The phone uses the patched osmocom-bb 168b8c5 SMS handler. In a synthetic
incoming transaction, the real control layer sends CP-ACK, delivers the
service centre and TPDU to the store, then returns RP-ACK with the
original RP reference. It waits for the peer's CP-ACK before asking MM
to release SAPI 3. The host test exposed a duplicate release there.
`gsm411_mm_send` forwards the control layer's request to MM and the old
`gsm411_trans_free` helper also allocated and sent a release for the same
transaction. After forwarding the request only local cleanup is needed.
This is a Layer 23 integration issue. It occurs after the peer's CP-ACK
and does not explain the missing RP acknowledgements during BTS restarts.

### Interruption during a segmented delivery

A local LAPDm release can leave a partial receive buffer. In gsm-next-sms3
the BTS sent two 20-byte I frames before losing the link. On a fresh SAPI 3
SABM the network retried with 20, 20 and 5 bytes. S75 sent CP-ACK and
RP-ERROR cause 96. The MSC logged invalid mandatory information. The
capture does not show the contents of the phone's reassembly buffer.

SieGSM's `osmocom.lapd_suspend` test reproduces that sequence in the
linked LAPD implementation. Before 55528a1, Layer 3 received the old
prefix together with the retry. An accepted SABM now clears the partial
message when it resets the sequence numbers. Ignored SABMs do not.
The test checks the 45 delivered bytes after both a local release and a
remote re-establishment. The existing suspension cases still check
outstanding and fully acknowledged transmit buffers.

For a two-way SMS test the MSC must mark the original database rows sent.
After that, check that the most recent SAPI 3 link was released and normal
service resumed before sending the reply. A retry may open a new link
after an earlier idle indication. In gsm-next-sms5 the first delivery
was acknowledged on retry, but the reverse send raced its release and
failed with error 21. Both direct MM connection active to idle and wait
for network command to idle occur in the captured serial logs.

### Cost of committing incoming text

The receive callback keeps the complete 17,802-byte safefile replacement
before RP-ACK. Empty slots can span whole NOR write buffers. After the
existing range and permission checks, the buffered program path compares
the requested words to the chip and omits the command if all match.
Changed buffers keep their original geometry and readback verification.
This does not authorize skipping an erase based on an FF read.

The AMD bus model writes one changed byte at the end of the middle of
three pages. It requires one buffered command, no commands on a repeat,
and a verification failure if FF is then requested over programmed data.
The live runs used the emulator and disposable flash copies. The
measurements do not establish latency on a physical handset.
