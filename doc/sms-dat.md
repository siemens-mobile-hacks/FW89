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
before edits. After an external change, restart FW89 to rebuild the index.

## Editing and recovery

FW89 stores new text in a free stock slot. Marking read changes only the
status. Deletion uses the cleared-slot pattern seen on S75. Changes use
a complete temporary file and the usual safefile recovery, so they need
space for another copy of the mailbox. The entire file is held in RAM only
during initial indexing and updates. Reading one message fetches its slots.

Incoming records preserve the service centre address from the network.
Locally encoded records carry the address type with no SMSC digits. Incoming timestamps use UTC. SUBMIT
has no send timestamp. FW89 keeps ordering, time and error information in
optional checksummed `/data/sms/NN.idx` files matched to the slot contents.
Losing a hint can lose this extra information. Existing v1 `NN.msg` files
stay separate and readable, including mark-read and delete. There is no
automatic migration or resubmission. Stock unsent records show as failed.

GSM-7 and UCS-2 text can be read, including alphanumeric originators.
Complete, unambiguous concatenations up to 480 UTF-8 bytes display as one
message. Reading or deleting one affects every constituent slot. Missing
or ambiguous parts and larger groups stay separate. EMS attachments and
formatting are not rendered. Outgoing multipart messages use one SUBMIT slot per part.
SIM storage remains separate work.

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
