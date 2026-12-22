# Emulator gaps

Problems found in pmb887x-emu: bugs, and hardware it doesn't model or models wrongly. FW89 never
works around them ([../decisions.md](../decisions.md) D13). An agent writes the problem up here,
stops that item, and names the file in its report. **Only the owner** forwards reports to the
emulator or bsp projects.

**File name:** `YYYY-MM-DD-<topic>.md`.

## Template

```markdown
# <One-line problem statement>

- Phone(s): el71 / s75
- Emulator: /workspace/pmb887x-emu, commit <hash>, binary <path>
- Found by: task <ID>
- Status: open | forwarded <date> | fixed in <commit>

## What happens
## What should happen
Name the evidence: a datasheet page, a bsp test validated on hardware, or stock-firmware behaviour
on real hardware.

## Minimal reproducer
The exact commands. Prefer a bsp-style bare-metal test or a short FW89 debug build. Attach logs
and screenshots under this folder (`<file>.assets/`).

## Effect on FW89
What is blocked, and what was left undone because of it.
```

## Open gaps

The emulator audit ([../research/emulator-audit.md](../research/emulator-audit.md), T0.2)
confirmed the two gaps known from research and found three more; the schematics research
added three.

| File | Phones | Gap |
|---|---|---|
| [S75 USB attachment](2026-12-21-s75-usb-attachment.md) | S75 | Virtual host configures storage while a handset reports no USB reset or PC plug event |
| [2026-12-21-el71-h263-display-timing.md](2026-12-21-el71-h263-display-timing.md) | el71 | Full-screen VUY preparation takes about 12 times as long on the handset in H.263 playback. Direct callbacks take 2.5 times as long. |
| [2026-12-20-dsp-jobs-time-out-on-handset.md](2026-12-20-dsp-jobs-time-out-on-handset.md) | el71 | Open. MP3/AAC synthesis and FIR time out only on the handset. The Dec 21 log shows 55 DSP restarts during video testing. FW89 limits synthesis retries in 35ad8768. |
| [2026-12-19-gsm-signal-level.md](2026-12-19-gsm-signal-level.md) | el71, s75 | Fixed virtual input level and uplink RSSI prevent testing signal-level changes |
| [2026-12-16-gsm-neighbour-downlink.md](2026-12-16-gsm-neighbour-downlink.md) | el71, s75 | Each virtual phone receives only its assigned cell, preventing live neighbour measurements and handover |
| [2026-12-16-gsm-trx-clock-skew.md](2026-12-16-gsm-trx-clock-skew.md) | el71, s75 | External osmo-bts-trx shuts down on stale clock indications during calls. The source of the drift is unresolved. |
| [2026-12-19-btvirt-pairing.md](2026-12-19-btvirt-pairing.md) | el71 | The separate btvirt radio issues two PIN requests during simultaneous authentication with Linux |
| [2026-12-19-s75-video-card-retry.md](2026-12-19-s75-video-card-retry.md) | s75 | Two-sector read retry during paused video mode changes, cause under investigation |
| [2026-12-19-bluemoon-controller.md](2026-12-19-bluemoon-controller.md) | SGOLD BlueMoon boards | The PMB8761 HCI and PCM endpoint is absent |
| [2026-12-19-irda-optical-link.md](2026-12-19-irda-optical-link.md) | s75, populated IrDA boards | USART1 SIR has no optical transceiver or peer endpoint |
| [2026-12-18-bright-6pla-lna-code-1.md](2026-12-18-bright-6pla-lna-code-1.md) | e71 | The Bright 6PLA model gives gain code 1 the lowest gain, where the stock orders it between codes 2 and 0; FW89 never sends it |
| [2026-12-17-nor-wait-states-not-modelled.md](2026-12-17-nor-wait-states-not-modelled.md) | s66, all | Memory timing charges a flash line fill the same on the slowest asynchronous alias as in burst mode: a NOR timing problem can't be seen or its fix measured |
| [2026-12-14-el71-panel-strap.md](2026-12-14-el71-panel-strap.md) | el71 | The panel strap isn't modelled: DIF_CS1 reads low in all six steps, which the stock table takes as the JBT6K71 (sub-variant 1); the other panel types can't be presented |
| [2026-12-14-charging-supervision.md](2026-12-14-charging-supervision.md) | el71, s75, s68, e71 | Charging can't be exercised: no charge current, no battery response to it, no fault bits (the charger event and interrupt are modelled) |
| [2026-12-15-pd161971a-panel.md](2026-12-15-pd161971a-panel.md) | e71, el71 | No PD161971A (type 3) panel model, and the unmodelled strap can't select it; FW89's driver is host-tested only |
| [2026-12-13-s66-i2c-generic-read.md](2026-12-13-s66-i2c-generic-read.md) | s66 | The emulator accepts the generic I²C register read (IRQD-clear receive, no CO/LRB checks) that fails on the real S66 PMIC bus: the speaker passed emulation but stayed silent on the phone |
| [2026-12-13-s66-ebu-con-after-cable-boot.md](2026-12-13-s66-ebu-con-after-cable-boot.md) | s66 | EBU_CON after the cable boot is 00000068 on the phone, 0 in the emulator. The phone stays at 26 MHz while the emulator runs at 104 MHz |
| [2026-12-12-host-folder-extraction.md](2026-12-12-host-folder-extraction.md) | el71 | Repeat extraction fails on a directory-backed memory card |
| [2026-12-11-fetch-span-indirect-jumps.md](2026-12-11-fetch-span-indirect-jumps.md) | el71, s75, s68 | Memory timing charges the code after `ldr pc`, `ldm …{pc}`, `mov pc, rN` or `bxj` as fetched, up to the next `b` or the page end: interpreters are overcharged and evict the modelled I-cache too often |
| [2026-12-11-restart-hides-pmic-window.md](2026-12-11-restart-hides-pmic-window.md) | el71, s75, s68 | An SCU_RST_CON restart never trips the PMIC: the machine reset resets its watchdog with every other block |
| [2026-12-11-no-jazelle.md](2026-12-11-no-jazelle.md) | el71, s75, s68 | No Jazelle: BXJ is a BX, JIDR/JOSCR/JMCR are constant 0, CP14 c3/c4 undefined |
| [2026-12-06-pmic-d1094xx.md](2026-12-06-pmic-d1094xx.md) | el71, s75 | PMIC: no lights, no restart after a switch-off, no start without END (watchdog, power-off and charger event modelled since 2026-12-14) |
| [2026-12-06-s75-w2182-missing.md](2026-12-06-s75-w2182-missing.md) | s75 (sl75, c81) | No W2182 multimedia chip: LCD and I2S wired straight to the SGOLD2, GPIO 87/89 unnamed |
| [2026-12-07-s75-w2182-host-bus.md](2026-12-07-s75-w2182-host-bus.md) | s75 | The W2182 window answers nothing (status never ready, no id, no registers): the GPIO set-up that holds the flash LED off can't be tested |
| [2026-12-11-sim-card-ignores-vdd-sim.md](2026-12-11-sim-card-ignores-vdd-sim.md) | el71, s75, s68 | The virtual SIM card answers without its supply: VDD_SIM (PMIC 0x06 bit 4) and the I/O pull-up are not modelled |
| [2026-12-07-no-write-protected-card.md](2026-12-07-no-write-protected-card.md) | el71, s75 | A read-only drive only sets the SD model's WP switch, never the CSD write-protect bits, so a write-protected card can't be presented |
| [2026-12-06-ssd1286-no-id-read.md](2026-12-06-ssd1286-no-id-read.md) | s75 | The SSD1286 model can't be read: R00 gives 0, not the device code |
| [2026-12-06-sd-card-programs-instantly.md](2026-12-06-sd-card-programs-instantly.md) | el71, s75 | The memory card programs a written block at once and is never busy |
| [2026-12-06-microphone-input-silent.md](2026-12-06-microphone-input-silent.md) | s75 | The S75 has no microphone: its recordings and call uplinks are silent (the EL71, E71 and S68 take QEMU's audio input since 2026-12-18) |
| [2026-12-06-s75-tch-measurements-invalid.md](2026-12-06-s75-tch-measurements-invalid.md) | s75 | In an unciphered call the S75 reports invalid measurements and its uplink has RXQUAL 7 (EL71, and the S75 with A5/1, are clean) |
| [2026-12-06-amr-call-radio-link-timeout.md](2026-12-06-amr-call-radio-link-timeout.md) | el71, s75 | AMR calls drop on radio link timeout right after assignment; FR and EFR work |
| [2026-12-06-egprs-uplink-tbf-silent.md](2026-12-06-egprs-uplink-tbf-silent.md) | el71 | On an EDGE cell the phone acks its EGPRS uplink assignment but never sends; GPRS attach fails |
| [2026-12-06-no-mmc-card.md](2026-12-06-no-mmc-card.md) | el71, s75 | An MMC card is only QEMU's eMMC model (the launcher's `--sdcard-type mmc`, not in `emu.py`): no MMC 3.x or RS-MMC card |
| [2026-12-06-sd-card-no-read-access-time.md](2026-12-06-sd-card-no-read-access-time.md) | el71, s75 | The emulated card answers reads in 2 clocks although its CSD says 1.5 ms access time |
| [2026-12-06-memory-timing-uncached-nor-copies.md](2026-12-06-memory-timing-uncached-nor-copies.md) | el71, s75 | Memory-timing mode charges copies from uncached NOR like cached SDRAM reads |
| [2026-12-06-s75-panel-strap.md](2026-12-06-s75-panel-strap.md) | s75 | The panel strap on DIF_CS1 reads 000, so the stock (and FW89) take the "unknown panel" fallback |
| [2026-12-16-s75-panel-selection.md](2026-12-16-s75-panel-selection.md) | s75 | PCF8882 and LR38826 profiles both return 000. W2182 selection, backlight and alternate-panel frames remain unverified. |
| [2026-12-06-usart-rate-not-enforced.md](2026-12-06-usart-rate-not-enforced.md) | el71, s75 | Any USART rate works: a host rate mismatch or a lost SET_SPEED can't be seen |
| [2026-12-06-bsp-set-speed-unrecoverable.md](2026-12-06-bsp-set-speed-unrecoverable.md) | any (bsp, @sie-js/serial) | bsp report: a lost SET_SPEED isn't answered, retried or recovered, and the phone then switches off |
| [2026-12-06-bsp-default-speed-ft232r.md](2026-12-06-bsp-default-speed-ft232r.md) | any (bsp) | bsp report: the default 1,625,000 baud can't be made by an FT232R |
| [2026-12-06-memory-timing-uncached-code-fetch.md](2026-12-06-memory-timing-uncached-code-fetch.md) | el71, s75 | Memory-timing mode charges code fetched from uncached NOR like cached code |
| [2026-12-06-afc-no-effect.md](2026-12-06-afc-no-effect.md) | el71, s75, e71 | The AFC output doesn't pull the reference: carriers are always exact |
| [2026-12-06-tpu-tx-decoders.md](2026-12-06-tpu-tx-decoders.md) | el71, s75 | TPU decoder codes 19–22 and RF triggers 48/49 of the stock's transmit window do nothing |
| [2026-12-06-gptu-tick-rate.md](2026-12-06-gptu-tick-rate.md) | el71 (hardware), el71, s75 | GPTU0's T2A reload period on hardware is a quarter of the model's: GPTU clock at 104 MHz or a 16-bit reload, open |
| [2026-12-06-ebu-sdram-timing-not-modelled.md](2026-12-06-ebu-sdram-timing-not-modelled.md) | el71, s75 | The SDRAM controller and bus timings are not modelled |
| [2026-12-06-s75-mp3-playback-halts.md](2026-12-06-s75-mp3-playback-halts.md) | s75 | Stock MP3 playback halts the firmware |
| [2026-12-07-s75-loudspeaker-gain-not-captured.md](2026-12-07-s75-loudspeaker-gain-not-captured.md) | s75, s68 | The WAV capture doesn't follow the loudspeaker gain (PMIC 0x50), and equal settings vary by 2–4 dB: the S75's volume can't be checked |
| [2026-12-10-sdram-self-refresh.md](2026-12-10-sdram-self-refresh.md) | el71, s75, s68 | SDRAM stays accessible during self-refresh (its status bits are modelled since 2026-12-16) |
| [2026-12-10-vvfat-delete-needs-next-write.md](2026-12-10-vvfat-delete-needs-next-write.md) | el71, s75 | A file deleted on a directory card (vvfat) stays in the host directory until the phone's next write |
| [2026-12-11-rx-level-and-noise-fixed.md](2026-12-11-rx-level-and-noise-fixed.md) | el71, s75, s68 | The one cell is always at −60 dBm and the noise scales with the receive gain: a receive gain 48 dB too low still finds the cell (the owner's S75 found none) |
| [2026-12-12-dmac-mem2mem-zero-time.md](2026-12-12-dmac-mem2mem-zero-time.md) | el71, s75 | PL080 memory-to-memory transfers finish the moment they start and don't share the bus: DMA blit timings are upper bounds |
| [2026-12-11-sim-card-waits-for-rxb.md](2026-12-11-sim-card-waits-for-rxb.md) | el71, s75, s68 | The virtual SIM card sends its next byte only after RXB is read: a slow reader never overruns, as it would with a real card |
| [2026-12-11-no-power-control-orders.md](2026-12-11-no-power-control-orders.md) | el71, s75 | The built-in cell has fixed power orders. The paired Osmocom network now orders changes |
| [2026-12-10-s68-flash-second-die.md](2026-12-10-s68-flash-second-die.md) | s68 | The S68 is modelled with one 64 MiB flash chip on CS0; the owner's S68 has two 32 MiB dies, CS0 and CS2 (confirmed on hardware) |
| [2026-12-14-m18-rewrite-of-programmed-a-half.md](2026-12-14-m18-rewrite-of-programmed-a-half.md) | e71, el71, s68 | A buffered program over an A half that already holds data completes at once; on the tester's E71 it timed out and left FFS_0 read only |
| [2026-12-17-sgold-s29ws256n-autoselect.md](2026-12-17-sgold-s29ws256n-autoselect.md) | s66 | S66v34 stops at its AMD autoselect with the S29WS256N, where the C75 stock runs (maybe the stock)|
| [2026-12-18-host-serial-speed-not-modelled.md](2026-12-18-host-serial-speed-not-modelled.md) | all | The host side of the serial port has no speed: a host and phone at different speeds still talk, and autobauding always finds 115200 |
| [2026-12-18-usart-rx-request-only-on-arrival.md](2026-12-18-usart-rx-request-only-on-arrival.md) | cx70 (SGOLD stocks) | RX requests come only when a byte arrives; the stock's one-byte handler, taken late, leaves bytes in the FIFO and its answers lag a line at fixed speeds |
| [2026-12-18-s65-s66-stock-data-abort.md](2026-12-18-s65-s66-stock-data-abort.md) | s65, s66 | The S65 and S66 stocks stop with a data abort (A0825598 / A08255B4) about 10 s after start |
| [2026-12-20-trxmux-remote-bind.md](2026-12-20-trxmux-remote-bind.md) | all | A remote trxmux peer address is also used for the local socket bind |
| [2026-12-20-el71-no-camera-sensor.md](2026-12-20-el71-no-camera-sensor.md) | el71 | The EL71 board attaches no camera sensor (only the E71 board has the OV9650); `siemens-el71+ov9650` adds it |
| [2026-12-20-s75-no-camera.md](2026-12-20-s75-no-camera.md) | s75 | No camera behind the (unmodelled) W2182; the S75 keeps its camera-bridge walk |
| [2026-12-20-no-mt9m111.md](2026-12-20-no-mt9m111.md) | el71, e71 | Only the OV9650 is modelled; the owner's EL71 has the MT9M111 (sensor 10), whose probe, tables and frame timing only the handset covers |
| [2026-12-20-ov9650-no-exposure.md](2026-12-20-ov9650-no-exposure.md) | el71, e71 | The OV9650 model has frame timing but no exposure, gain, banding or night mode; the video timing's rescaling is checked only as register values |
| [2026-12-20-cif-stops-without-pixel-clock.md](2026-12-20-cif-stops-without-pixel-clock.md) | el71, e71 | The CIF's busy clears at a stop although the sensor's clock went off mid-frame; on the handset it stays set and the drain times out. Only the host fakes catch the camera's old power-down order |
| [2026-12-19-builtin-cell-no-neighbours.md](2026-12-19-builtin-cell-no-neighbours.md) | all | The built-in cell's SI2 lists no neighbours, so the idle rotation's neighbour rounds never run |
| [2026-12-12-pmic-parts-types-1-3-5.md](2026-12-12-pmic-parts-types-1-3-5.md) | el71, s75, s68 | No PMIC part for the stock's types 1, 3 and 5, or for an unknown identification |
| [2026-12-13-el71-brf6150-no-slow-clock.md](2026-12-13-el71-brf6150-no-slow-clock.md) | el71 | The BRF6150 answers HCI without its 32 kHz slow clock |
| [2026-12-13-s66-mmc.md](2026-12-13-s66-mmc.md) | s66 | No memory card behind the Epson bridge |
| [2026-12-16-pcu-one-phase-reservation.md](2026-12-16-pcu-one-phase-reservation.md) | el71, s75 | osmo-pcu, not the emulator: one-phase GPRS reservations outlive a multislot class update |
| [2026-12-16-s75-burst.md](2026-12-16-s75-burst.md) | s75 | Code runs from flash although the die's read mode and BUSCON's burst mode disagree |
| [2026-12-17-cx75-side-key-exit.md](2026-12-17-cx75-side-key-exit.md) | cx75 | Holding the [4,10] side key at idle ends the emulator; maybe the stock |
| [2026-12-17-keypad-without-32k.md](2026-12-17-keypad-without-32k.md) | s66, probably all | The keypad scans while the RTC's 32 kHz clock is off |
| [2026-12-17-sdram-geometry-never-aliases.md](2026-12-17-sdram-geometry-never-aliases.md) | s66, all | Any SDRMCON geometry and timing works; no address ever folds onto another |
| [2026-12-17-ppm-screendump-row-padding.md](2026-12-17-ppm-screendump-row-padding.md) | c65, c72, sl65 | QEMU's PPM `screendump` writes row padding, so screenshots of 130-pixel-wide screens are skewed; the emulated panel is right |
| [2026-12-18-flash-programs-slow.md](2026-12-18-flash-programs-slow.md) | el71, s75, s68 | Flash word programs cost far more host time than on an older emulator |
| [2026-12-18-gauge-start.md](2026-12-18-gauge-start.md) | el71 | No supply state kept across a watchdog switch-off, and one battery voltage for every load |
| [2026-12-19-builtin-cell-lu-always-accepted.md](2026-12-19-builtin-cell-lu-always-accepted.md) | all | The built-in cell never ignores or rejects a location update |
| [2026-12-19-mic-clock-under-load.md](2026-12-19-mic-clock-under-load.md) | el71, e71 | The microphone falls behind the timer on a loaded host |
| [2026-12-20-s66-ram-poweroff.md](2026-12-20-s66-ram-poweroff.md) | s66 | The emulator keeps running after FW89's RAM build switches the phone off |
| [btvirt-inquiry-visibility.md](btvirt-inquiry-visibility.md) | s75 | BlueZ's btvirt, not the emulator: a hidden phone still answers an inquiry |
| [2026-12-21-el71-slider-open-holds-gpio39.md](2026-12-21-el71-slider-open-holds-gpio39.md) | el71 | The slider sensor's `OPEN` output holds GPIO 39 low, so `haltest`'s EXTI1 test on that pin fails |

### Recheck on 631b8405c5 (2026-12-21)

Emulator 631b8405c5: qemu ea7781bb72, hwdb 30775c5, bsp 8c28842. Its QEMU changes since dd0ab6e4fe
mostly restructure the models. None of the gaps rechecked below is fixed; the EL71 slider one is new.

- **Rerun, unchanged:** the S65 and S66 stock data aborts, the skewed C65 screenshot (cause found), the CX75 side key,
  the EL71 and S75 panel straps (in FW89's logs). The S66 with the S29WS256N still stops at the same
  point, but the emulator no longer exits.
- **Same in the source or board files:** AFC, SDRAM timing, geometry and self-refresh, memory timing
  (uncached copies and fetches, indirect jumps, NOR wait states), card timing and write protection,
  SSD1286 read, TPU decoders, USART rate and host speed, PMW, Jazelle, SIM supply and RXB, PMIC
  parts, BRF6150 slow clock, keypad clock, fixed signal levels, Bright 6PLA gain code 1, the built-in
  cell, CIF stop, OV9650 exposure, trxmux bind address, and the parts no board has (W2182, BlueMoon,
  MT9M111, PD161971A, the S68's second die, the S75's microphone, the EL71's camera, the S66's card).
- **Not rechecked:** the others, among them every gap that needs the Osmocom network or a handset.

The reports name files as they were when written. Since this version the chip's modules are in
`qemu/hw/ifx/<module>/` (they were `qemu/hw/arm/pmb887x/<module>.c`), the DMA controller and MCI in
`qemu/hw/amba/`, the memory timing in `qemu/hw/ifx/soc/pmb887x/timings/`, and the boards in
`hwdb/board/` (they were `bsp/lib/data/board/`).

## Fixed upstream

Gaps that pmb887x-emu fixed, checked on 2026-12-19 against /workspace/pmb887x-emu-latest, commit
902ba35e62 (qemu f0a9edbadf, bsp cc9194c), and removed from this folder. The commit is the
pmb887x-emu one that first carries the fix, with the qemu or bsp commit in brackets.

- `2026-12-06-cfi-flash-instant-operations.md`: NOR program and erase finished at once and suspend did nothing; 88ed528a8f and 3972368285 (qemu fb1127b5eb, 14f21eeb55: Intel and AMD program and erase timing)
- `2026-12-06-ebu-flash-write-protect-ignored.md`: BUSCON.WRITE didn't protect flash windows; 3aeaa621f0 (qemu 58fe09abaf)
- `2026-12-14-clc-gated-register-access.md`: a register access with the module's CLC off passed silently instead of a data abort; 13dcfdd713 (qemu 3c5762dfbd)
- `2026-12-10-tpu-access-before-clock.md` (and its `.ru.md`): a TPU write before TPU_CLC was taken; 13dcfdd713 (qemu 3c5762dfbd)
- `2026-12-11-mmicif-window-byte-access.md`: the MMICIF window refused byte accesses; 13dcfdd713 (qemu 3c5762dfbd, `min_access_size` 1)
- `2026-12-06-el71-card-detect-polarity.md`: card detect was active-low and ignored card power; bc725c42ac (qemu f92ba2836d, bsp 5f31191)
- `2026-12-12-sim-card-atr-fixed.md`: the virtual SIM's ATR was always 3B 10 95; 2f6ddc8e2e (qemu 8f5e126e3e, `gsm-sim.atr`)
- `2026-12-06-ac-tx-reads-low-under-usart.md`: AC_TX read low while USART0 owned it; ee69dcee34 (qemu bd8e6d8e34)
- `2026-12-07-m18-program-regions.md`: M18 program regions (object and control mode, SR8/SR9) weren't modelled; c3bed08413 and cb7c53e681 (qemu eafe4cac29, 5fa01c999d)
- `2026-12-06-builtin-cell-large-llc-frames.md`: the built-in cell dropped uplink LLC frames over 251 bytes and accepted N201-U 1520; afab95887a (qemu 1ca9080373)
- `2026-12-11-cell-uplink-assignment-to-unassigned-tfi.md`: the built-in cell addressed an uplink assignment by an unconfirmed downlink TFI; afab95887a (qemu 1ca9080373)
- `2026-12-10-cell-pacch-assignment-after-ccch-access.md`: the built-in cell sent a downlink assignment on the PACCH after a CCCH access; afab95887a (qemu 1ca9080373)
- `2026-12-15-s75-s68-no-brf6150.md`: the S75 and S68 had no BRF6150; 85fefaa169 (bsp 82abae2)
- `2026-12-19-camera-cif.md`: the CIF's ID read 0 and it couldn't capture; dd0ab6e4fe (qemu 0831352cbc)
- `2026-12-19-video-rf-gpio.md`: boards stopped at a missing RF3EN or RF2EN input of the PMIC. Seen only while the emulator was being updated; gone with dd0ab6e4fe
- `2026-12-15-e71-no-brf6150.md`: `siemens-e71` had no BRF6150; 85fefaa169 (bsp 82abae2)
- `2026-12-06-battery-adc-fixed.md`: the battery and analog inputs couldn't change while the phone ran; 2f6ddc8e2e (qemu 8f5e126e3e, bsp 43e8e23)
- `2026-12-06-el71-board-names.md`: EL71 slider switch and key names swapped, DIF_HD without EXTI7; 93f5cf02ef and bc725c42ac (bsp 8bf8f31, ed6d39f, 7500e76)
- `2026-12-06-el71-slider-fixed.md`: the EL71 slider couldn't be moved; bc725c42ac (bsp ed6d39f)
- `2026-12-06-rtc-reseeded-at-reset.md`: the RTC was reseeded from the host at every reset; 94f78e70aa (qemu 8016c441f0)
- `2026-12-17-s66-rtc-reseeded-at-reset.md`: the same on the PMB8875; 94f78e70aa (qemu 8016c441f0)
- `2026-12-06-s68-sd-slot.md`: the S68 inherited a card slot it doesn't have; bc725c42ac (bsp 5f31191)
- `2026-12-10-s68-keypad-unfitted-keys.md`: the S68 had two keys the phone lacks; bc725c42ac (bsp ed6d39f)
- `2026-12-06-sleep-stall-without-data-cable.md`: without the data cable the stock hung in its SCCU sleep; 6c57ccee4a
- `2026-12-12-gsm-timer-runs-during-sccu-sleep.md`: the TPU kept counting during the SCCU sleep and the stock resynchronised every 13-17 s; c306d1df27 and 81919fd5c6 (qemu f929caf29a, c569dc2a98)
- `2026-12-17-adc-self-run-no-interrupt.md`: self-running ADC conversions never completed; 0e002a6c5a (qemu 0651864199)
- `2026-12-11-stock-temperature-stale.md`: TPU-triggered ADC conversions never converted, so the stock's board temperature was a stale 243.0 K; a0797ee72c (qemu c8219da700)
- `2026-12-13-cf75-stock-display.md`: the CF75 stock's screenshots were black despite DIF traffic; 6d1c4b8ba3 (qemu f2dc5dd66c, bsp 39dd932: the S6B33B2 panel)
- `2026-12-15-pmic-key-click-crash-tone.md`: the PMIC's key-click generator made no sound; 3aeaa621f0 (qemu 4d69f11d20)

## Not emulator gaps

Reports closed for another reason and removed; the git history has them.

- `2026-12-10-cell-network-closes-host-on-phone-data.md`: slirp was blamed for ending the host's
  connection during a GPRS download. It was the browser's own TLS close_notify, sent when its fetch
  timer ran out; fixed in FW89 (SDK 0.11).
- `2026-12-10-cpu-clock-change-time.md`: GPRS after a call failed, and CPU clock switches were blamed.
  It failed as often without them: an intermittent stall of FW89's GPRS uplink, fixed 2026-12-11.
- `2026-12-11-el71-card-boot-hang.md`: the owner's EL71 stopped in a card boot that passed in the
  emulator. The test used an SDSC card; with an SDHC image the emulator stops too
  ([../hw/boot-handover.md](../hw/boot-handover.md) fact 36).
- `2026-12-11-stock-stalls-after-scu-reset.md`: the stock switched itself off as asked; now
  [../research/stock-restart-controls.md](../research/stock-restart-controls.md).
- `2026-12-14-el71-flash-chip-intel.md`: the EL71 board has the ST flash, the owner's phone the Intel
  0089:887E. The emulator has that part and a board file can select it: `siemens-el71+flash-0089.887e`
  starts the stock, which programs it (2026-12-21). FW89's EL71 tests still run on the ST part.
- Older automation scripts use `PMB887X_KEYSEQ`, which the emulator no longer supports; the scripts
  are outdated.
