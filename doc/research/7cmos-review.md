# 7cmOS: can its code serve a cell monitor for FW89?

Reviewed on 2026-12-15 from a clone of <https://git.fasoley.net/fasoley-dev/7cmOS> (branch
`7cmos/nokia-leo`, commit `6af792c`, 14 December 2026), read only, outside every FW89 tree. The
question was whether its code could be used for FW89's cell monitor ([gsm-cell-monitor.md](../gsm-cell-monitor.md)).

**Verdict: there is nothing to port.** 7cmOS is MIT licensed like FW89, so its code could be
used, but it has no cell monitor, and the GSM part it inherited from FW89 is the state before the
SieGSM split, not something newer. Its own telephony is Android's radio layer of a Nokia 6300 4G,
which has nothing in common with the Siemens baseband. FW89's monitor is written from scratch on
FW89's stack; 7cmOS contributed the idea only.

## License

- `LICENSE` is FW89's own text, unchanged: MIT, "Copyright (c) 2026 FW89 contributors". Its
  `README.md` calls the rest "Upstream FW89 documentation".
- Of the 431 `.c`/`.h` files under `apps/`, `ui/`, `services/`, `platform/`, `lib/`, `hal/`,
  `sdk/` (431 files) carries `SPDX-License-Identifier: MIT`; none lacks it.
- `THIRD_PARTY.md` is FW89's list plus SQLite 3.55 (public domain, vendored under
  `third_party/sqlite`), tinyalsa for the Linux port, and the Tailscale client (BSD-3-Clause)
  and Telegram packages it bundles for the Nokia (`native/`). These are its Nokia business, not
  something FW89 needs.
- No blobs of Siemens, BenQ or Infineon origin: the largest files in the tree are fonts, codecs,
  the mockup page and the lint fixtures; the only `.bin` is `test/lint/blob-name-bin/fullflash.bin`
  (FW89's own lint fixture). Its `AGENTS.md` is FW89's "no Siemens code or data" rule text.
- So its code is under a license compatible with FW89's, and AGENTS.md "Code and licenses"
  would allow using it with attribution.

## How far it diverged

- **History:** three commits, all named "Sync 7cmOS source snapshot" on 14 December 2026 by
  "7cmOS Source Sync". Its README names a tag of the fork point, `nokia-leo-fw89-base`, in the
  author's working tree; the publication has neither that tag nor any history to compare. FW89's
  main has about 1400 commits.
- **Target:** the `7cmos/nokia-leo` branch is "a native phone UI for the TA-1294 [Nokia 6300 4G]
  on its Android 6 vendor kernel and services". 87 files under `linux/` (an Android RIL client,
  QMI probes, a browser over WPE WebKit, update and recovery scripts), 18 under `native/`
  (a package format, Tailscale, Telegram). 4273 files against FW89's 5067; 387 of them are new
  against FW89 (mostly `linux/`, `native/`, `os/`), and FW89 has 449 more files that 7cmOS
  lacks: all of `third_party/siegsm` and `lib/srt`, most of `services/telephony`.
- **GSM:** no `third_party/siegsm`. Its `platform/gsm-l1/` is the pre-SieGSM copy (nine files,
  no `l1_afc.c`, `l1_agc.c`, `l1_txpwr.c`), `services/telephony/src/l1.c` is the old bridge that
  FW89 moved into SieGSM, and `third_party/osmocom` has FW89's old patches. It never received the
  ciphering fix, the AFC and AGC work or the L1CTL port of December 2026.
- **UI:** the same LVGL 9 app manager, widgets and SDK (`ui/` differs from FW89's in 37 files,
  mostly the Nokia's Linux port and its new apps). A phone app for the Nokia (`apps/calls`, `apps/settings/call_services.c`,
  `ims.c`, `vpn.c`, `wireless.c`) over Android's RIL.

## Its cell monitor

There is none. A search for `cell monitor`, `netmon`, `net monitor`, `engineering mode`,
`field test` over the tree matches only `doc/hw/gsm-l1-dsp.md` and `doc/hw/gsm-l1.md`, FW89's own
documents. `rxlev`, `rxqual`, `arfcn`, `bsic` appear in FW89's inherited L1 and bridge, in
`tools/gsmnet`, and in `services/telephony/src/l1.c`'s debug lines (`telephony: pm scan …`,
`fbsb …`), which FW89 has too. The Nokia's network state is whatever Android's
`android_wifi.c`, `network.c` and `ril.c` report; `native/sysinfo/main.c` prints device
information, no radio measurements.

## Per component

| Component | Usable for FW89's cell monitor? | Why |
|---|---|---|
| `platform/gsm-l1`, `services/telephony` | No | Older than FW89's; FW89's SieGSM has them and more. Using them would be a regression. |
| `ui/`, `sdk/` | No need | FW89's own, a few files apart for the Nokia's Linux port; FW89's list screen and SDK are the base already. |
| `linux/`, `native/`, `apps/calls`, `settings/*_services.c` | No | Android RIL and QMI of a Qualcomm-based feature phone; no layer 1, no system information, nothing shared with the PMB887x. |
| Documents (`doc/`) | No | FW89's documents at the fork point, older than FW89's. |
| License | Compatible | MIT, FW89's text. |

## What FW89's monitor borrows

The idea only: a list of live radio values for debugging. OsmocomBB's own `cell_log` tool (the
same layer23 data, GPL-2.0-or-later) is the prior art for what to show; FW89's monitor reads the
same structures through its own port (`osmo_l23_cell()`), not that tool.
