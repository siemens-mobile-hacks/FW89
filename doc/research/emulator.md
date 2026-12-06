# The emulator (pmb887x-emu)

Sources:
- `/workspace/pmb887x-emu`: README, `docs/usage.md`, `docs/debug-output.md`, `src/main.cpp`,
  `tools/unit.py`, `tools/audio_check.py`. It is a CMake wrapper around a qemu fork in `qemu/`;
  the board configs and register data come from the `bsp/` submodule.
- `/workspace/pmb887x-emu-web/doc/`: the browser port's notes.
- `/workspace/es89/tools/emu.py`: the SE89 driver.
- Built binary: `/workspace/pmb887x-emu/build-fresh/pmb887x-emu`.

## What it models for the EL71

| Part | Model |
|---|---|
| Boot | Real BROM dump at 0x0, then the Siemens bootcore from the fullflash, then the firmware. EL71 has `cpu.rev=0x10`. |
| CPU peripherals | EBU, USART0/1, SSC, SIM, USB (register level only), VIC, DMAC (PL080-style), CAPCOM, GPIO, SCU (incl. watchdog), CGU, SCCU, RTC, GPTU0/1, STM, ADC, keypad, DSP, GPRSCU, AFC, TPU, DIF v2, MMCI/MCI, USIF, I2C v2, MMICIF, TCM (`qemu/hw/arm/pmb887x/`) |
| NOR | `cfi-flash`, ST M58PR512LE (0x0020/0x8819), OTP and EFA in side files |
| LCD | JBT6K71 as a QEMU display (`hw/lcd/`), so `screendump` works |
| PMIC | `hw/pmic/d1094xx`: I2C registers, audio routing, the ON/OFF key. **No** watchdog, shutdown, charger, light or interrupt behaviour (Plan review; T0.2 audits it) |
| Keypad | `hw/input/key-matrix.c` from the board TOML |
| DSP | TeakLite at instruction level with the real mask ROM (`qemu/hw/arm/pmb887x/dsp/`, JIT in `dsp/tcg.c`), DSP peripherals including AFE and I2S |
| Audio | QEMU audio output; capture to WAV with `-- -audio driver=wav,path=X.wav,out.frequency=48000` |
| Memory card | `--sdcard` with an image or a directory (a directory appears as a 504 MB FAT16 card; changes are lost on exit). Images over 2 GiB become SDHC, which the phones don't support |
| GSM | RF chip + TPU + DSP at the air-interface level, with a built-in cell or an Osmocom network (`--gsm-trxmux`, `--gsm-osmotrx`; `/workspace/bts-emulator`) |
| SIM | Virtual card, or a real one through PC/SC |
| Not modelled | Bluetooth, camera, the CIF unit, a USB connection to the host |

## Running FW89 in it

- **Command:** `pmb887x-emu --device siemens-el71 --fullflash COPY.bin`.
  - Always pass `--device`. Model detection reads a record inside the firmware area, which FW89
    replaces.
  - Never pass `--rw` on an original file: it lets the emulator write to the fullflash. FW89's
    tools run on copies.
- **Fullflash:** a copy of the user's fullflash with FW89 written into the firmware slot. The
  real bootcore then starts FW89 exactly as on a phone.
- **Serial-boot mode:** the bsp's unit tests use a mode without a fullflash: `-W` starts a tiny
  ROM that waits for a serial byte, and `bsp/boot.sh app.bin` loads code through the BROM.
  FW89's bare-metal HAL tests (T2.3) can use the same path.
- **Options:**
  - `--serial` (pty, or tcp:/unix: through the host tools);
  - `--gdb` (gdb server on :1234, CPU halted; `gdb-multiarch` is installed);
  - `--trace`, `--trace-io`, `--trace-log` (register access logs with decoded fields and PC);
  - `--qemu-monitor` (monitor socket: `screendump`, `sendkey`, `xp`, `pmemsave`, `quit`);
  - `--headless`;
  - `--qemu-icount` (repeatable timing);
  - `--startup ONLINE|OFFLINE|PTEST`;
  - `--accessory NAME` (default `data-cable`):
    - EL71 also accepts `headset-mono`, `headset-stereo`, `music-cable`, `usb-cable`, …;
    - S75 also accepts `headset-mono`, `headset-stereo`, `music-set`, `desktop-charger`,
      `usb-cable`, ….
  - Arguments after `--` go to QEMU.
- **Keys** (QEMU names, as used by emu.py):
  - `f1`/`f2` softkeys, `f3` send, `f4` END, `kp_enter` joystick press, arrows;
  - `0`–`9`, `kp_multiply` (*), `kp_divide` (#);
  - these phones have no `C` (clear) key; the right softkey erases in text input (D20);
  - `f5` music, `f6` play/pause, `kp_add`/`kp_subtract` volume.

## Behaviour FW89 must expect

- **END is held at power-on.** The default `ONLINE` scenario holds END for about 5 s (the power-on
  press). FW89 must ignore END until it has been released once.
- **Headsets take the console.** Headset accessories reuse the USART0 lines, so the serial
  console is unusable in headset tests. Use `data-cable` (the default) otherwise.
- **The stock firmware hangs without the data cable** about 15 s after start, in its sleep routine
  ([../emu-gaps/2026-12-06-sleep-stall-without-data-cable.md](../emu-gaps/2026-12-06-sleep-stall-without-data-cable.md)).
  Stock-firmware checks therefore keep the default `data-cable`.
- **The MCI quirk is on both phones.** The ELKA and x75 includes both set the
  `sync_on_datactrl` quirk for the MCI controller. The validated `bsp/unit/mmci/sdcard.c` shows
  what that means for the driver.
- **Later target: the S68 reports a card slot.** The S68 board inherits an SD slot from the ELKA
  include, although the real phone has none (to be reported in `../emu-gaps/` when the S68 is
  taken up).
- **The ESN search on a new flash.** When `<flash>.esn` doesn't exist next to the flash file, the
  emulator searches all 2^32 ESNs for the one the fullflash's security records were built from
  (up to about 30 s on a fast host), then writes the sidecar
  (`/workspace/pmb887x-emu/docs/recalc-siemens-fullflash.md`). It reads the bootcore and EEPROM
  regions, which FW89 never changes. Neither `EL71v45.bin` nor `S75v40lg1.bin` has a sidecar
  today. FW89's tools therefore keep one `.esn` per base fullflash in a cache and copy it next to
  every flash they make (T0.2, T1.1). For FW89 flashes the search doesn't run: the emulator can't
  identify a flash whose firmware slot was replaced and uses its default ESN; the driver passes the
  base's ESN instead ([emulator-audit.md](emulator-audit.md#esn)).
- **Timing is not cycle-accurate.** Performance numbers from the emulator do not transfer to real
  phones.
- **The PMIC watchdog isn't modelled.** A run without a reset proves nothing about the PMIC
  watchdog service; check the `GPIO_PM_WADOG` (= `GPIO_DSPOUT1` on both phones) toggles in a
  `--trace-io GPIO` log instead.
- **Boot times for comparison:** SE89 needs about 25 s to boot, stock S68 about 40 s.

## Automation that already exists

FW89's own driver is `tools/emu/emu.py` (T0.2, [../development.md](../development.md#emulator-driver));
what the emulator models was audited in [emulator-audit.md](emulator-audit.md). The tools below
are what it was built from.

- **`/workspace/es89/tools/emu.py`.** Starts a copy of a fullflash in the background with a
  monitor unix socket. Commands: `key`, `shot` (screendump → PNG), `script` (sleep/key/shot
  lines), `mon`, `stop`. Each instance's state lives in `build/run/<name>/` under es89's own
  directory, and its default device is `siemens-s68`. FW89 copies it under MIT (decision D15)
  and adds serial capture, `--sdcard`, WAV capture and PNG comparison. **Don't run es89's copy
  from FW89 tasks:** it writes into es89. Before T0.2 lands, run the emulator directly on a copy
  in your worktree's `tmp/`.
- **`/workspace/pmb887x-emu/tools/unit.py`.** Bridges a pty to the emulator, boots a test
  program over serial, parses TAP output, optionally captures audio, and checks
  `# AUDIO-EXPECT:` lines with `tools/audio_check.py` (tone frequency and duration).
- **Older scripts** in `/workspace/pmb887x-emu` (`boot-test.sh`, `capture.sh`, `gdb-probe.sh`).
  Some use `PMB887X_KEYSEQ`, which current builds no longer support.

## Rules

Emulator bugs and missing models are reported in `../emu-gaps/` and never worked around
(decision D13).
