# Emulator gaps

Problems in pmb887x-emu: bugs, and hardware it doesn't model or models wrongly. One file per
problem, with a reproducer.

- FW89 never works around a gap in the firmware ([../decisions.md](../decisions.md) D13): a
  workaround would distort it for real phones. Whoever finds one writes it up here and stops that
  item.
- **Only the owner** forwards reports to the emulator, bsp or other projects.
- A report is deleted once the emulator in use has the fix. Check that in its source or with the
  reproducer.

The emulator in use is `/workspace/pmb887x-emu-latest` at 5ce5b26bc7 (qemu 09e814446e, hwdb 6f8befb,
bsp 70fe036). The chip's modules are in `qemu/hw/ifx/<module>/`, the DMA controller and MCI in
`qemu/hw/amba/`, the memory timing in `qemu/hw/ifx/soc/pmb887x/timings/`, the boards in
`hwdb/board/`. A status "seen in the source" means that the code or board file at that version still
has the gap; "not rerun" means that nobody has checked it there.

## Not gaps, but good to know

How to drive the emulator is in [../testing.md](../testing.md#emulator-driver).

- **Always pass `--device`.** The emulator identifies a fullflash by a record in the firmware area,
  which FW89 replaces.
- **END is held for the first 5 s** (the `ONLINE` start). FW89 ignores END until it was up once.
- **A switch-off ends the emulator only after a flash boot.** With `--wait-for-serial` (RAM boot) the
  machine resets instead and waits for the next cable boot.
- **Time isn't cycle-accurate.** Speeds measured in the emulator don't transfer to phones.
- **ARM926 multiply operands.** QEMU can execute [overlapping registers that ARMv5
  disallows](2026-12-29-armv5-multiply.md). Check assembler diagnostics as well as playback.
- **The stock EL71 locks its keypad** after about a minute at idle; `key kp_divide:2500` (hold #)
  unlocks it.
- **An intact stock fullflash needs its own ESN.** With the default one the stock's screen stays
  black. `emu.py` finds and passes it; a flash with FW89 in it doesn't need it.
- **The card as a directory** is a FAT16 card, and the phone's changes to it are lost at the end.

## Template

File name: `YYYY-MM-DD-<topic>.md`.

```markdown
# <One-line problem statement>

- Phones: el71 / s75 / ...
- Status: open, <seen in the source of / reproduced on / not rerun on> <emulator commit>

## What happens
## What should happen
Name the evidence: a datasheet page, a bsp test validated on hardware, or stock-firmware behaviour
on real hardware.

## Minimal reproducer
The exact commands. Prefer a bsp-style bare-metal test or a short FW89 build. Attach logs
and screenshots under this folder (`<file>.assets/`).

## Effect on FW89
What can't be tested because of it, and what covers it instead.
```

## Open gaps

### CPU, memory and flash

| Report | Phones | Gap |
|---|---|---|
| [cx70-stock-boot](2026-12-30-cx70-stock-boot.md) | CX70 | Stock v56 stalls before display or radio initialization |
| [ebu-sdram-timing-not-modelled](2026-12-06-ebu-sdram-timing-not-modelled.md) | all | SDRAM set-up and bus timings have no effect |
| [sdram-geometry-never-aliases](2026-12-17-sdram-geometry-never-aliases.md) | all | Any SDRMCON geometry works; no address folds onto another |
| [sdram-self-refresh](2026-12-10-sdram-self-refresh.md) | all | SDRAM stays accessible during self-refresh |
| [s75-burst](2026-12-16-s75-burst.md) | s75 | Code runs although the die's read mode and BUSCON's burst mode disagree |
| [s66-ebu-con-after-cable-boot](2026-12-13-s66-ebu-con-after-cable-boot.md) | s66 | EBU_CON after the cable boot is 0, on the phone 68 |
| [s68-flash-second-die](2026-12-10-s68-flash-second-die.md) | s68 | One 64 MiB chip instead of two 32 MiB dies; no repeat above a small chip |
| [gptu-chained-timer-overflows](2026-12-26-gptu-chained-timer-overflows.md) | all | A chained GPTU timer costs 100,000 host events a second, so everything that computes is slower |
| [monitor-io-timestamps](2026-12-29-monitor-io-timestamps.md) | E71, S68 | Consecutive reads in one monitor command can appear with decreasing virtual timestamps |
| [branch-at-page-end-from-mmio](2026-12-26-branch-at-page-end-from-mmio.md) | all | The emulator aborts on a branch into the last bytes of a page it runs as MMIO |
| [m18-rewrite-of-programmed-a-half](2026-12-14-m18-rewrite-of-programmed-a-half.md) | e71, el71, s68 | A buffered program over a programmed A half completes; an E71 timed out |
| [sgold-s29ws256n-autoselect](2026-12-17-sgold-s29ws256n-autoselect.md) | s66 | The stock stops at its AMD autoselect (maybe the stock) |
| [flash-programs-slow](2026-12-18-flash-programs-slow.md) | el71, s75, s68, s66 | Flash programs cost far more host time than phone time |
| [dmac-mem2mem-zero-time](2026-12-12-dmac-mem2mem-zero-time.md) | all | Memory-to-memory DMA takes no time and doesn't share the bus |
| [gptu-tick-rate](2026-12-06-gptu-tick-rate.md) | el71 | GPTU0's reload period is four times the hardware's |

Memory-timing mode (`PMB887X_MEMORY_TIMING=1`):

| Report | Gap |
|---|---|
| [memory-timing-uncached-nor-copies](2026-12-06-memory-timing-uncached-nor-copies.md) | Copies from uncached NOR cost as much as cached SDRAM |
| [memory-timing-uncached-code-fetch](2026-12-06-memory-timing-uncached-code-fetch.md) | Code in uncached NOR costs as much as cached code |
| [nor-wait-states-not-modelled](2026-12-17-nor-wait-states-not-modelled.md) | A flash line fill ignores wait states and burst mode |
| [fetch-span-indirect-jumps](2026-12-11-fetch-span-indirect-jumps.md) | Code after an indirect jump counts as fetched, so interpreters are overcharged, and cold code with many calls |

### Power, clocks and keypad

| Report | Phones | Gap |
|---|---|---|
| [pmic-d1094xx](2026-12-06-pmic-d1094xx.md) | all | No lights, no restart after a switch-off, no start without END |
| [pmic-parts-types-1-3-5](2026-12-12-pmic-parts-types-1-3-5.md) | el71, s75, s68 | No PMIC part for the stock's types 1, 3 and 5 or an unknown id |
| [charging-supervision](2026-12-14-charging-supervision.md) | all | No charge current, no battery response, no faults |
| [pmic-events-before-start](2026-12-29-pmic-events-before-start.md) | all | No PMIC event is latched before the start; no overtemperature |
| [gauge-start](2026-12-18-gauge-start.md) | el71 | No supply state across a watchdog switch-off; one battery voltage for every load |
| [restart-hides-pmic-window](2026-12-11-restart-hides-pmic-window.md) | el71, s75, s68 | An SCU reset resets the PMIC's watchdog too |
| [s66-i2c-generic-read](2026-12-13-s66-i2c-generic-read.md) | s66 | An I²C read the real PMIC bus rejects works |
| [keypad-without-32k](2026-12-17-keypad-without-32k.md) | s66, probably all | The keypad scans without the 32 kHz clock |
| [sk65-keypad-ghost-volume](2026-12-29-sk65-keypad-ghost-volume.md) | SK65 | A numeric or QWERTY key can also queue a volume transition |
| [sl65-slider](2026-12-27-sl65-slider.md) | sl65 | No slider sensor, and its pins raise no interrupt |
| [el71-slider-open-holds-gpio39](2026-12-21-el71-slider-open-holds-gpio39.md) | el71 | The slider sensor holds GPIO 39 low; `haltest`'s EXTI1 test fails |
| [cx75-side-key-exit](2026-12-17-cx75-side-key-exit.md) | cx75 | Holding a side key at idle ends the emulator (maybe the stock) |

### Display and camera

| Report | Phones | Gap |
|---|---|---|
| [s75-panel-selection](2026-12-16-s75-panel-selection.md) | s75 | No board with the LR38826A panel; its model has other window registers |
| [ssd1286-no-id-read](2026-12-06-ssd1286-no-id-read.md) | s75 | The SSD1286 can't be read |
| [el71-panel-strap](2026-12-14-el71-panel-strap.md) | el71, e71 | The panel strap reads low in all six steps |
| [s1d13732-command-polarity](2026-12-26-s1d13732-command-polarity.md) | cx75, m75 | The bridge ignores the LCD command polarity: an LR38826A behind it stays black |
| [pd161971a-panel](2026-12-15-pd161971a-panel.md) | e71, el71 | No PD161971A panel |
| [el71-h263-display-timing](2026-12-21-el71-h263-display-timing.md) | el71 | Preparing and sending full-screen video takes far longer on the phone |
| [ov9650-no-exposure](2026-12-20-ov9650-no-exposure.md) | el71, e71 | No exposure, gain, banding or night mode |
| [w2182-camera-forgiving](2026-12-27-w2182-camera-forgiving.md) | s75 | The bridge's camera path works without soft reset and SDRAM timing; the stock doesn't find the OV9650 |
| [sgold-bridges-without-camera](2026-12-27-sgold-bridges-without-camera.md) | SGOLD | The S1D13716 and S1D13732 have no camera side |
| [s1d13732-memory-address-high](2026-12-27-s1d13732-memory-address-high.md) | s66, s65, cx75, m75 | Register 0024 written after 0022 is ignored |
| [s1d13716-register-select](2026-12-27-s1d13716-register-select.md) | cx65 and the others with this chip | Register numbers are ORed together |
| [pmb8875-gpio39-no-exti](2026-12-27-pmb8875-gpio39-no-exti.md) | SGOLD | GPIO 39 raises no external interrupt |
| [cif-stops-without-pixel-clock](2026-12-20-cif-stops-without-pixel-clock.md) | el71, e71 | The CIF's busy bit clears although the sensor's clock stopped mid-frame |

### Sound and DSP

| Report | Phones | Gap |
|---|---|---|
| [microphone-input-silent](2026-12-06-microphone-input-silent.md) | s75 | The S75 has no microphone |
| [sgold-boards-without-a-microphone](2026-12-26-sgold-boards-without-a-microphone.md) | all SGOLD but the cx75 and m75 | No microphone at the PMIC's input: recordings are silent |
| [mic-clock-under-load](2026-12-19-mic-clock-under-load.md) | el71, e71, s66, c65 | The microphone falls behind the timer on a loaded host |
| [s66-headset-supply](2026-12-29-s66-headset-supply.md) | s66, el71, s75 | The model cuts stereo headset output on the stock PMIC settings |
| [s75-loudspeaker-gain-not-captured](2026-12-07-s75-loudspeaker-gain-not-captured.md) | s75 | The WAV capture doesn't follow the loudspeaker gain |
| [s75-mp3-playback-halts](2026-12-06-s75-mp3-playback-halts.md) | s75 | Stock MP3 playback halts the firmware |
| [dsp-jobs-time-out-on-handset](2026-12-20-dsp-jobs-time-out-on-handset.md) | el71 | FW89's DSP programs time out only on the phone |
| [headset-button](2026-12-26-headset-button.md) | el71, s75 | The headset has no button |
| [bluetooth-address](2026-12-26-bluetooth-address.md) | el71, e71, s75, s68 | The address given to the Bluetooth controller does not reach the virtual radio |

### Memory card

| Report | Phones | Gap |
|---|---|---|
| [sd-card-no-read-access-time](2026-12-06-sd-card-no-read-access-time.md) | el71, s75 | Reads answer in 2 clocks |
| [vvfat-delete-needs-next-write](2026-12-10-vvfat-delete-needs-next-write.md) | all | A deleted file stays in the host directory until the next write |
| [host-folder-extraction](2026-12-12-host-folder-extraction.md) | el71 | Repeat extraction fails on a directory card |
| [sd-read-overrun](2026-12-19-sd-read-overrun.md) | el71, s75 | A card read the host serves late overruns the FIFO: the words come in one loop, before the DMA can run |
| [s66-mmc](2026-12-13-s66-mmc.md) | s66, s65 | No memory card behind the Epson bridge |

### Serial port, USB, IrDA and Bluetooth

| Report | Phones | Gap |
|---|---|---|
| [s68-stock-serial](2026-12-30-s68-stock-serial.md) | S68 | Stock v31 reaches idle but does not answer the serial probe |
| [usart-rate-not-enforced](2026-12-06-usart-rate-not-enforced.md) | all | Any USART rate works |
| [host-serial-speed-not-modelled](2026-12-18-host-serial-speed-not-modelled.md) | all | The host side has no speed; autobauding finds 115200 |
| [serial-input-waits-for-the-clock](2026-12-26-serial-input-waits-for-the-clock.md) | all | Characters for a UART without a clock wait instead of being lost; AC_RX's level ignores them |
| [usart-rx-request-only-on-arrival](2026-12-18-usart-rx-request-only-on-arrival.md) | cx70 | RX requests come only when a byte arrives |
| [s65-s66-stock-data-abort](2026-12-18-s65-s66-stock-data-abort.md) | s65, s66 | The stocks stop with a data abort about 10 s after start |
| [s75-usb-attachment](2026-12-21-s75-usb-attachment.md) | s75 | USB attaches whatever the connector's lines do |
| [irda-optical-link](2026-12-19-irda-optical-link.md) | s75 | No optical transceiver or peer |
| [el71-brf6150-no-slow-clock](2026-12-13-el71-brf6150-no-slow-clock.md) | all with a BRF6150 | The controller answers without its 32 kHz clock |
| [btvirt-inquiry-clock](btvirt-inquiry-clock.md) | all with a BRF6150 | The model and btvirt time an inquiry on two clocks |
| [brf6150-acl-clock](2026-12-29-brf6150-acl-clock.md) | E71 with btvirt | A delayed host can hold up controller credits while the phone runs |
| [brf6150-radio-queries](2026-12-29-brf6150-radio-queries.md) | all with a BRF6150 | Missing link quality, transmit power and failed contact counter |
| [bluemoon-controller](2026-12-19-bluemoon-controller.md) | SGOLD | No PMB8761 BlueMoon |

### GSM radio and SIM

| Report | Phones | Gap |
|---|---|---|
| [afc-no-effect](2026-12-06-afc-no-effect.md) | all | The AFC doesn't pull the reference |
| [gsm-signal-level](2026-12-19-gsm-signal-level.md) | all | Fixed input level and uplink RSSI |
| [rx-level-and-noise-fixed](2026-12-11-rx-level-and-noise-fixed.md) | all | The noise scales with the gain, so any gain finds the cell |
| [bright-6pla-lna-code-1](2026-12-18-bright-6pla-lna-code-1.md) | e71 | Gain code 1 gives the lowest gain |
| [tpu-tx-decoders](2026-12-06-tpu-tx-decoders.md) | el71, s75 | Decoder codes 19–22 and RF triggers 48/49 do nothing |
| [builtin-cell-no-neighbours](2026-12-19-builtin-cell-no-neighbours.md) | all | The built-in cell lists no neighbours |
| [builtin-cell-lu-always-accepted](2026-12-19-builtin-cell-lu-always-accepted.md) | all | The built-in cell never fails a location update |
| [no-power-control-orders](2026-12-11-no-power-control-orders.md) | all | The built-in cell orders one fixed power level |
| [gsm-neighbour-downlink](2026-12-16-gsm-neighbour-downlink.md) | all | On the two-cell network each phone hears only its own cell |
| [gsm-pmb627x-uplink-delay](2026-12-27-gsm-pmb627x-uplink-delay.md) | cx70, c72 | No answer to the phone's bursts on the Osmocom network: they arrive 4¼ bits early |
| [gsm-trx-clock-skew](2026-12-16-gsm-trx-clock-skew.md) | el71, s75, s66, c75, m65, c6v, c72 | osmo-bts-trx shuts cells down for late clock indications |
| [amr-call-radio-link-timeout](2026-12-06-amr-call-radio-link-timeout.md) | el71, s75 | AMR calls drop right after assignment |
| [s75-tch-measurements-invalid](2026-12-06-s75-tch-measurements-invalid.md) | s75 | Unciphered calls give invalid measurements and uplink RXQUAL 7 |
| [egprs-uplink-tbf-silent](2026-12-06-egprs-uplink-tbf-silent.md) | el71 | The phone never sends on an EGPRS uplink assignment |
| [sim-card-ignores-vdd-sim](2026-12-11-sim-card-ignores-vdd-sim.md) | all | The SIM card answers without its supply |

### Other projects

| Report | Project | Problem |
|---|---|---|
| [bsp-set-speed-unrecoverable](2026-12-06-bsp-set-speed-unrecoverable.md) | bsp, @sie-js/serial | A lost SET_SPEED can't be recovered |
| [bsp-default-speed-ft232r](2026-12-06-bsp-default-speed-ft232r.md) | bsp | The default speed can't be made by an FT232R |
| [btvirt-pairing](2026-12-19-btvirt-pairing.md) | BlueZ btvirt | Two PIN requests, wrong key type |
| [btvirt-inquiry-visibility](btvirt-inquiry-visibility.md) | BlueZ btvirt | A hidden phone answers an inquiry |
| [btvirt-link-policy](2026-12-29-btvirt-link-policy.md) | BlueZ btvirt | Role Discovery and Write Link Policy Settings are refused |
| [pcu-one-phase-reservation](2026-12-16-pcu-one-phase-reservation.md) | OsmoPCU | Reservations outlive a multislot class update |

## Fixed upstream

Fixed in the emulator in use. An older emulator still shows them, and results taken on one may
depend on them.

- QEMU invalidates translated code when NOR is rewritten (`1b740b0848`). The S66
  can install a different firmware build over ADB and restart into the new code
  in the same emulator process.
- NOR program and erase take their time, suspend works, M18 program regions and BUSCON.WRITE are
  enforced.
- A register access with the module's CLC off is a data abort (it passed silently).
- EL71: the slider can be moved, the slider switch and key names are right, card detect follows the
  card's power.
- S68: no card slot and no keys the phone lacks.
- E71, S75 and S68: a BRF6150.
- S75: the W2182 is modelled, with the panel and the camera behind it (f98915fef6; not in 631b8405c5).
- The battery voltage and board temperature can change while the phone runs; TPU-triggered and
  self-running ADC conversions complete.
- The RTC keeps its time over a reset.
- The stock sleeps without the data cable, and the TPU stops during the SCCU sleep.
- AC_TX no longer reads low while USART0 owns it.
- The virtual SIM's ATR can be set (`gsm-sim.atr`).
- The virtual SIM sends independently of RXB reads, so a late receiver can overrun
  ([SIM RXB](2026-12-11-sim-card-waits-for-rxb.md)).
- The built-in cell takes uplink LLC frames over 251 bytes and assigns downlink channels correctly
  after a CCCH access.
- The PMIC's watchdog, power-off, charger event, key click, regulator outputs and microphone ADC are
  modelled.
- S68: the WAV capture follows the loudspeaker gain.
- The CIF and the OV9650 (EL71, E71) are modelled; there is an MT9M111 model (no board uses it).
- Memory cards are busy while they program, keep the CSD's write-protect bits (`--sdcard-state`), and
  can be an MMC 3.x or 4.x card (`--sdcard-type`).
- A remote trxmux address no longer has to be a local one.
- PPM screenshots of screens whose width isn't a multiple of 4 are right.
