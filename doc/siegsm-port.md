# SieGSM's port in FW89

SieGSM (`third_party/siegsm`) is the GSM/GPRS stack: layer 1 on the DSP, the SIM protocol and
OsmocomBB's layer23. Since API 1.0 it knows nothing of FW89 or NuttX; its API and the port it
asks of a firmware are in `third_party/siegsm/doc/api.md`. This note says where FW89 implements
that port and what it keeps for itself.

| SieGSM port | FW89 implementation | Built into |
|---|---|---|
| `siegsm/port/l1hw.h` (TPU, RF, AFC, DSP, calibration, board, sensors, CPU) | `platform/gsm/l1hw.c`: forwards to `hal/tpu.h`, `hal/rf.h`, `hal/afc.h`, `hal/dsp.h`, `platform/dsp.h`, `platform/power.h`, `platform/cpu.h`, EELITE/EEFULL readers, `board.h` | NuttX chip library (`os/nuttx/arch/pmb887x/Make.defs`), with `platform/` |
| `siegsm/port/simhw.h` | `platform/gsm/simhw.c` over `hal/sim.h` | chip library; `os/bare` for the `sim` haltest suite |
| `siegsm/port/os.h`, `siegsm/port/log.h` | `platform/gsm/os.c` over `hal/os.h` | chip library |
| `siegsm/port/net.h` (DNS) | `os/nuttx/siegsm/net.c` (NuttX's `dns_add_nameserver`) | `osmo_core` |
| Osmocom port directory (`SIEGSM_OSMO_PORT_DIR`) | `os/nuttx/siegsm/`: `config.h`, `prefix.h` (NuttX getopt macros), `include/` header shims, `osmo_tun.c` (TUN over `/dev/net/tun`), `osmo_nuttx.c` (getopt bridge, `getppid`) | `osmo_core` |

The Osmocom port directory includes NuttX headers, so it lives under `os/` (AGENTS.md, layering),
although its code is compiled by SieGSM's CMake into the Osmocom libraries.

The drivers SieGSM no longer carries are FW89 HAL drivers again: `hal/src/{tpu,rf,afc,sim}`
with their headers in `hal/include/hal/`, their suites in `test/hal/suites/`, and
`test/host/platform/test_rf_power.c`. The calibration tests that read a real fullflash through
FW89's EELITE reader (`test_l1_{afc,agc,modu}.c`) are FW89 host tests.

FW89 keeps everything that is FW89's: the telephony service (`services/telephony`), the
configuration file layer23 reads (its path goes in `argv`; D113 moves it under
`/data/fw89var`), the SMS store, settings, the bus events to the UI, the emulator tests'
images. SieGSM's layer 1 and SIM sources are still compiled by FW89 (NuttX chip library and
`os/bare`), now with `third_party/siegsm/include` on the path instead of FW89's own headers.

Build flags FW89 passes to SieGSM: `SIEGSM_DEBUG` with `FW89_DEBUG`, `SIEGSM_RECEIVE_ONLY` with
`FW89_RAMBOOT`.

Checking that SieGSM stays independent: `third_party/siegsm/tools/check_independent.sh`
(standalone build with FW89 and NuttX headers poisoned).
