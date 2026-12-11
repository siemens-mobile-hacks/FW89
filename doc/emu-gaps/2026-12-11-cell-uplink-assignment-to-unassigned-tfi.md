# The built-in cell addresses a PACKET UPLINK ASSIGNMENT to a downlink TFI the phone hasn't been given

- Phone(s): s75, el71 (any phone on the built-in cell)
- Emulator: /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad), binary
  `build-fresh/pmb887x-emu`
- Found by: the GPRS uplink-stall task (2026-12-11), `telephony.py --both`
- Status: open

## What happens

`qemu/hw/gsm/gsm-bts-gprs.c`:
- `rlc_downlink_assign()` (1253) sets `dl->state = GSM_BTS_DL_ACTIVE` and the TBF's TFI at once;
  on the PACCH the PACKET DOWNLINK ASSIGNMENT is only queued (`downlink_assignment_pending`);
- `gsm_bts_gprs_transmit_block()` (1509) sends a pending PACKET UPLINK ASSIGNMENT before it
  (1526 before 1539);
- `rlcmac_encode_uplink_assignment()` (1072) addresses the uplink assignment by the Global TFI of
  the downlink TBF whenever `dl.state == GSM_BTS_DL_ACTIVE` (1083), and by the TLLI otherwise.

So when a downlink TBF is started while the phone is getting an uplink TBF (its PACKET
RESOURCE REQUEST in a single block allocation, `rlcmac_handle_resource_request`, 1420–1430),
the uplink assignment goes out first, addressed to a TFI the phone has not been given; the
same happens when the downlink assignment is lost (the phone hears two of the three downlink
blocks of a 13-frame period, [../hw/gsm-l1-dsp.md](../hw/gsm-l1-dsp.md) fact 28). The phone
drops the assignment, the cell's uplink TBF is granted (USF) unused until N3101 releases it.

S75, `telephony.py --both`, the access after the call (`DRLCMAC` at info level, frame numbers
from the phone's log):

| fn | Event |
| --- | --- |
| 4912 | the phone's RACH; a single block allocation on the CCCH; its PACKET RESOURCE REQUEST (TLLI) |
| 4930– | downlink data for TFI 4, which the phone has no assignment for |
| 5031 | PACKET UPLINK ASSIGNMENT addressed by downlink TFI 4: `Rx Pkt UL ASS: MS not found` |
| 5039 | the PACKET DOWNLINK ASSIGNMENT for TFI 4 |
| then | the uplink TBF granted unused; downlink TBFs 5–10 started and dropped after their polls |

## What should happen

A Global TFI identifies a TBF the MS has been assigned (3GPP TS 44.060, the Global TFI IE); until
the PACKET DOWNLINK ASSIGNMENT has been sent (and, with a poll, acknowledged), the uplink assignment in answer to a
PACKET RESOURCE REQUEST that carried the TLLI is addressed by that TLLI. Proposed fix: address by
the downlink TFI only when the downlink assignment is no longer pending (or the TBF has had an
answer from the phone, `dl->unanswered_polls` reset by a PACKET DOWNLINK ACK/NACK), otherwise by
the TLLI.

## Minimal reproducer

```sh
python3 tools/fw89.py build --board s75 --debug
# services/telephony/src/telephony.c: add DRLCMAC,3 to the log mask for the "MS not found" line
test/emu/telephony.py --board s75 --no-build --both --name gap-pua   # several runs
```

Before FW89's SI13 fix (2026-12-11) it showed in about one run in three; the phone left the
PDCH at T3192 0 ms, so the cell's PACCH assignments were often unheard. Since, the phone keeps
the PACCH for the cell's T3192 and it wasn't seen in 23 runs; the ordering is unchanged.

## Effect on FW89

The uplink TBF waits for T3168. libosmo-gprs then went back to a single block that had passed
and stayed there (no T3180): GPRS after the call failed (`third_party/osmocom/patches/
rlcmac-t3168-single-block.patch` fixes that: a new packet access). With the fix the access is
made again after T3168 (2 s), so a page loads, later.
