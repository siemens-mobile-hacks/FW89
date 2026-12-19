# S75 on an unciphered traffic channel: invalid measurement reports, uplink RXQUAL 7

- Phone(s): s75 (the el71 is not affected)
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: not rerun (needs the Osmocom network); can't tell. Filed on
  /workspace/pmb887x-emu, commit ef7555cf19 (qemu 96ef1208ad, bts 01955ac), binary
  `build-fresh/pmb887x-emu`; Osmocom network from native packages (`tools/gsmnet/gsmnet.py`)
- Found by: task S8.1
- Status: open; cause not isolated

## What happens

In an unciphered voice call on the Osmocom network (TCH/F, FR or EFR), the stock S75's SACCH measurement reports
carry the "measurement not valid" flag (osmo-bsc shows `Flags: DLinval`, no downlink RXLEV or
RXQUAL), and osmo-bts measures its uplink at RXQUAL 7 (bit error rate over 12.8 %) at a normal
level (−60 dBm). The call still connects and stays up. The stock EL71 on the same network, in the
same calls, reports valid downlink values (RXLEV −59 dBm, RXQUAL 0) and has uplink RXQUAL 0.
Seen in all four unciphered calls checked (four network starts; the S75 on cell 0 and on cell 1;
FR and EFR; `--a5 0` and `--a5 3`, which ends up unciphered because neither phone has A5/3). In
the one call with A5/1 ciphering the S75 was clean: valid reports, RXLEV −61 dBm, RXQUAL 0 both
ways. So the fault seems tied to unciphered traffic channels on the S75.

## What should happen

A phone with a clean −60 dBm signal reports valid measurements with RXQUAL 0 both ways, as the
EL71 does. The air interface model is shared (`qemu/hw/gsm/`), so the difference is in what the
S75's DSP firmware gets from the emulator's DSP or RF models on a traffic channel.

## Minimal reproducer

```sh
python3 tools/gsmnet/gsmnet.py start --sgsn PATCHED_SGSN    # see doc/research/emulator-gsm.md §3
python3 tools/gsmnet/stock_check.py --out tmp/tch --skip sms,gprs
python3 tools/gsmnet/gsmnet.py stop
grep -E 'IMSI:|Flags|RXQ' tmp/tch/bsc-lchans.txt
```

`bsc-lchans.txt` is osmo-bsc's `show lchan`, taken during the call. For the S75's IMSI
(001010000001001):

```
Flags: DLinval
RXL-FULL-ul:  -60 dBm, RXL-SUB-ul:  -60 dBm RXQ-FULL-ul: 7, RXQ-SUB-ul: 7
```

and for the EL71's (001010000001000):

```
RXL-FULL-dl:  -59 dBm, RXL-SUB-dl:  -59 dBm RXQ-FULL-dl: 0, RXQ-SUB-dl: 0
RXL-FULL-ul:  -60 dBm, RXL-SUB-ul:  -60 dBm RXQ-FULL-ul: 0, RXQ-SUB-ul: 0
```

## Effect on FW89

- **G4 (voice) on the S75:** speech-quality and measurement-report checks can't use the S75 in
  the emulator; the EL71 can. v1's own measurement reporting (G1) is checked on the EL71 first.
