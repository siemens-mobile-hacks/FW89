# The cell monitor (apps/cellmon)

An engineering screen for debugging FW89's GSM work: the serving cell, its system information,
the dedicated channel, layer 1's own values and the neighbour cells, live, a line per value. It
shows what the stack holds, not what a measurement instrument would see: where the stack has no
value, the line says `--`.

## Opening it

Open **Menu → Developer → Cell monitor**. Press Back to return to Developer.

The console command is also available:

- the debug console (an emulator or cable run with `--serial`): `fw89 cellmon` starts the app,
  brings it to the front and prints every line as `cellmon: <label>: <value>` for the log and
  the tests;
- the Terminal app runs the UI's console commands, so the same line typed there should open it
  too; typing it with the keypad's multi-tap was not got right in the emulator (2026-12-15), so
  that way is unverified.

It is in the task switcher while it runs ("Cell monitor").

## The lines and where they come from

The values are read every 480 ms (a SACCH multiframe) through the SDK (`fw89_cell_get()`,
`sdk/include/fw89/cell.h`): services/telephony's `telephony_cell()`
(`services/telephony/src/cell.c`) joins what two layers know:

- **layer23** (OsmocomBB's mobile app, in `third_party/siegsm/third_party/osmocom/port/inproc`):
  `osmo_l23_cell()` (`l23_cell.c`, `siegsm/l23/osmo_l23_cell.h`) reads the cell selection
  (`gsm322_cellsel`), the radio resource (`gsm48_rrlayer`) and the receive statistics the L1CTL
  callbacks keep (`rx_meas_stat`). Read only: nothing talks to the stack's thread.
- **layer 1** (`third_party/siegsm/platform/gsm-l1`): the diagnostic getters `gsm_l1_rx_info()`
  and `gsm_l1_camped()` of `include/siegsm/l1.h`.

The lines are made by `fw89_cell_line()` (`sdk/src/cell.c`); the screen and the console show the
same text. The texts are technical, so they stay English whatever the language.

| Line | Value | Source |
|---|---|---|
| State | the cell selection's state (selecting, camped, camped on any cell, connected, …) and mobility management's substate | layer23 `cellsel.state`, `mmlayer.substate` |
| Cell | `ARFCN <n> <band>` | `cellsel.sel_arfcn`; the band from the number |
| BSIC | `<hex>  NCC <n>  BCC <n>` | `sel_si.bsic` |
| PLMN | `<MCC>-<MNC>`, and `GPRS` when SI13 was received | `sel_cgi.lai.plmn`, `sel_si.si13` |
| LAC, CI | `<hex> (<decimal>)` | `sel_cgi` |
| RXLEV | `<0..63> (<dBm>)`: layer 1's last level for the serving cell; the dBm are the level above −110 dBm | layer 1 `gsm_l1_rx_info().rxlev` |
| C1/C2 | `<C1> / <C2> dB`, when layer23 has calculated them (it does so when it evaluates a reselection) | `cellsel.c1`, `c2` |
| SI | the system information types received | `sel_si.si1` … `si13` |
| Resel | RXLEV-ACCESS-MIN in dBm and the reselection hysteresis in dB | `sel_si.rxlev_acc_min_db`, `cell_resel_hyst_db` |
| CCCH | the control channel configuration of SI3 and T3212 in seconds | `sel_si.ccch_conf`, `t3212` |
| Power | layer 1's power control level for the bursts, SI3's MS-TXPWR-MAX-CCH (a GSM 05.05 power level) and the timing advance of the bursts | layer 1 `gsm_l1_rx_info()`: `tx_power`, `tx_ta`; `sel_si.ms_txpwr_max_cch` |
| AFC | the AFC value as written and the frequency error of the cell search, in Hz (`+30 Hz`) | layer 1 `gsm_l1_rx_info().afc`, `gsm_l1_camped()`'s `freq_err` (the FCCH result's word, Hz: doc/hw/gsm-l1-rf.md fact 42) |
| Chan | the dedicated channel (`TCH/F <ts>`, `SDCCH/4 <sub>`, `SDCCH/8 <sub>`), its training sequence and `HOP`, or `idle` | `rrlayer.dm_est`, `cd_now` |
| Cipher | `A5/<n> on` or `off` on a dedicated channel, with the power level the network ordered; `--` in idle | `rrlayer.cipher_on`, `cipher_type`, `cd_now.ind_tx_power` |
| L1 meas | blocks received since the stack's last SACCH period, the bit errors the DSP flagged in them and the mean SNR | `rx_meas_stat`: `frames`, `berr`, `snr` |
| NB n | up to eight neighbours, strongest first: `ARFCN <band> <dBm>  BSIC <hex>  C1 <n>`; in connected mode the measurement results of the dedicated channel, else the cell selection's neighbour list | `rrlayer.meas` (`gsm48_rr_meas`), else `cellsel.nb_list` |

## What it does not show

- **RXQUAL full and sub:** layer 1 reports no RXQUAL (the equaliser's metric goes to layer23 as
  SNR and bit errors, [research/gsm-gap-list.md](research/gsm-gap-list.md) gap 7). `L1 meas`
  shows what there is.
- **RXLEV sub:** layer 1 reports one level per block.
- **Neighbour BSIC and C1/C2 in idle mode:** only for a neighbour whose system information
  layer23 has read (the cell selection reads the strongest candidates); `BSIC` is left out
  otherwise.
- **The frame number, a live clock:** layer 1 keeps it in its scheduler; nothing exposes it yet.
- **A transmit power level in dBm and a transmit timing advance other than 0:** the level is the
  stock's from calibration (layer 1's `tx_level`); timing advance needs propagation delay, which
  the emulator has none of.

## Tests

- Host: `test/host/sdk/test_cell.c` (ctest `sdk.test_cell`): every line for a cell with all values
  set, the empty cell, the channel numbers, the pieces that vary, the neighbour limit and a short
  buffer.
- Emulator: `test/emu/cellmon_test.py` (check.sh row `cellmon`, EL71 and S75, `--alone`): the
  Osmocom network with two cells; `fw89 cellmon` must name ARFCN 512, DCS1800, BSIC 00,
  001-01, LAC 1, CI 0, a level 1..63 with its dBm, mobility management in normal service and
  ARFCN 517 as neighbour; the monitor stays in front and answers again.

  ```sh
  python3 test/emu/cellmon_test.py --board el71 --no-build --name cellmonitor-cellmon
  ```
