# AMR calls drop on radio link timeout right after assignment

- Phones: el71, s75
- Status: open, cause not isolated; not rerun on 631b8405c5 (needs the Osmocom network). First seen
  with OsmoBTS 1.12.0 (osmo-bts-trx) and OsmoBSC 1.15.0

## What happens

When the network offers AMR first (`gsmnet.py start --codecs amr,fr`), the BSC assigns TCH/F with
`SPEECH_AMR` (both phones list AMR first in their bearer capability). Each phone completes the
assignment, then osmo-bts stops receiving it: "radio link timeout counter S reached zero, dropping
connection", RSL Connection Failure (cause 0x01) in both cells, and the call is released with cause
47 before it is answered. The caller (`ATD1001;`) gets `NO DIALTONE`, the callee's `ATA` gets
`NO CARRIER`. The same calls with FR (`--codecs fr`) and EFR (`--codecs efr,fr`) stay up.

## What should happen

An AMR full-rate call connects like an FR or EFR call. The phones announce AMR, and the stock
firmware supports it on real networks.

## Minimal reproducer

```sh
python3 tools/gsmnet/gsmnet.py start --sgsn PATCHED_SGSN --codecs amr,fr   # ../gsm-test-network.md
python3 tools/gsmnet/stock_check.py --out tmp/amr --skip sms,gprs
python3 tools/gsmnet/gsmnet.py stop
grep -h 'radio link timeout' build/gsmnet/logs/bts*.log
```

`stock_check` reports `a dials b`, `b rings`, then fails at `ATA`. With `--codecs efr,fr` it passes
(`speech channel: SPEECH_EFR`). The emulator's traffic channel carries bursts and doesn't know the
codec, so the fault is in the DSP or baseband models under the AMR configuration, or in
osmo-bts-trx's AMR handling with a virtual radio.

## Effect on FW89

Test calls use FR and EFR. AMR can't be tested in the emulator.
