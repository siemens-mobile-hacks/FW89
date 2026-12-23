# S75 on an unciphered traffic channel: invalid measurement reports, uplink RXQUAL 7

- Phones: s75 (the el71 is not affected)
- Status: open, cause not isolated; not rerun on 631b8405c5 (needs the Osmocom network)

## What happens

In an unciphered voice call on the Osmocom network (TCH/F, FR or EFR) the stock S75's SACCH
measurement reports carry the "measurement not valid" flag (osmo-bsc `Flags: DLinval`), and osmo-bts
measures its uplink at RXQUAL 7 (bit error rate over 12.8 %) at a normal level (−60 dBm). The call
connects and stays up. The stock EL71 in the same calls reports valid values (RXLEV −59 dBm, RXQUAL 0)
and has uplink RXQUAL 0. Seen in all four unciphered calls checked (the S75 on cell 0 and cell 1, FR
and EFR, `--a5 0` and `--a5 3`, which ends up unciphered because neither phone has A5/3). In the one
call with A5/1 the S75 was clean, so the fault seems tied to unciphered traffic channels on the S75.

## What should happen

Valid measurements with RXQUAL 0 both ways, as on the EL71. The air model is shared, so the
difference is in what the S75's DSP firmware gets from the DSP or RF models on a traffic channel.

## Minimal reproducer

```sh
python3 tools/gsmnet/gsmnet.py start --sgsn PATCHED_SGSN    # ../gsm-test-network.md
python3 tools/gsmnet/stock_check.py --out tmp/tch --skip sms,gprs
python3 tools/gsmnet/gsmnet.py stop
grep -E 'IMSI:|Flags|RXQ' tmp/tch/bsc-lchans.txt    # osmo-bsc's "show lchan" during the call
```

S75 (IMSI 001010000001001): `Flags: DLinval`, `RXQ-FULL-ul: 7, RXQ-SUB-ul: 7`. EL71
(001010000001000): `RXL-FULL-dl: -59 dBm … RXQ-FULL-dl: 0`, `RXQ-FULL-ul: 0`.

## Effect on FW89

Speech quality and measurement reports are checked on the EL71, not on the S75.
