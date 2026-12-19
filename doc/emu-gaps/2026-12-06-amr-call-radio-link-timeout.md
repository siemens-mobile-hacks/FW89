# AMR calls drop: radio link timeout right after assignment

- Phone(s): el71, s75
- Emulator: /workspace/pmb887x-emu-latest, commit 902ba35e62 (qemu f0a9edbadf, bsp cc9194c),
  rechecked 2026-12-19: not rerun (needs the Osmocom network); no qemu change to the TCH or AMR path
  since it was filed, so can't tell. Filed on /workspace/pmb887x-emu, commit ef7555cf19 (qemu
  96ef1208ad, bts 01955ac), binary `build-fresh/pmb887x-emu`; Osmocom network from native packages
  (`tools/gsmnet/gsmnet.py`, OsmoBTS 1.12.0 osmo-bts-trx, OsmoBSC 1.15.0)
- Found by: task S8.1
- Status: open; cause not isolated

## What happens

When the network offers AMR first (`gsmnet.py start --codecs amr,fr`), the BSC assigns TCH/F
with `SPEECH_AMR` (both phones list AMR first in their bearer capability). Each phone completes
the assignment (`Rx ASSIGNMENT COMPLETE`), then osmo-bts stops receiving it: "radio link timeout
counter S reached zero, dropping connection", RSL Connection Failure (cause 0x01, radio link
failure) in both cells, BSSMAP Clear Request, and the call is released with cause 47 before it
is answered. The caller (`ATD1001;`) gets `NO DIALTONE`, the callee's `ATA` gets `NO CARRIER`.

The same calls with FR (`--codecs fr`) and EFR (`--codecs efr,fr`) connect and stay up.

## What should happen

An AMR full-rate call connects like an FR or EFR call. The phones announce AMR, and the stock
firmware supports it on real networks.

## Minimal reproducer

```sh
python3 tools/gsmnet/gsmnet.py start --sgsn PATCHED_SGSN --codecs amr,fr   # §3 of the research doc
python3 tools/gsmnet/stock_check.py --out tmp/amr --skip sms,gprs
python3 tools/gsmnet/gsmnet.py stop
grep -h 'radio link timeout' build/gsmnet/logs/bts*.log
```

`stock_check` reports `a dials b`, `b rings`, then fails at `ATA`; each `bts*.log` has one
"radio link timeout counter S reached zero" line. With `--codecs efr,fr` instead, the check
passes (`speech channel: SPEECH_EFR`).

The emulator side of a traffic channel doesn't depend on the codec (it carries bursts); the codec
changes what the phone's DSP firmware does with them. The fault is in the DSP or baseband models
under the AMR configuration, or in osmo-bts-trx's AMR handling with a virtual radio; not
isolated.

## Effect on FW89

- **G4 (voice):** test calls with FR and EFR. AMR (the codec most real networks use) can't be
  tested in the emulator until this is understood.
