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
| [2026-12-18-bright-6pla-lna-code-1.md](2026-12-18-bright-6pla-lna-code-1.md) | e71 | The Bright 6PLA model gives gain code 1 the lowest gain, where the stock orders it between codes 2 and 0; FW89 never sends it |
| [2026-12-17-nor-wait-states-not-modelled.md](2026-12-17-nor-wait-states-not-modelled.md) | s66, all | Memory timing charges a flash line fill the same on the slowest asynchronous alias as in burst mode: a NOR timing problem can't be seen or its fix measured |
| [2026-12-14-el71-panel-strap.md](2026-12-14-el71-panel-strap.md) | el71 | The panel strap isn't modelled: DIF_CS1 reads low in all six steps, which the stock table takes as the JBT6K71 (sub-variant 1); the other panel types can't be presented |
| [2026-12-14-clc-gated-register-access.md](2026-12-14-clc-gated-register-access.md) | el71 | A DIF register write before CLC enables the module is a data abort on hardware (FAR f7100010) but passes silently in the emulator, so the tests can't catch CLC order bugs |
| [2026-12-14-charging-supervision.md](2026-12-14-charging-supervision.md) | el71, s75, s68 | Charging can't be exercised: no charger or fault interrupts, no charge current, the battery voltage and board temperature fixed |
| [2026-12-15-pd161971a-panel.md](2026-12-15-pd161971a-panel.md) | e71, el71 | No PD161971A (type 3) panel model, and the unmodelled strap can't select it; FW89's driver is host-tested only |
| [2026-12-15-pmic-key-click-crash-tone.md](2026-12-15-pmic-key-click-crash-tone.md) | all | The PMIC's key-click generator (0x42 bit 3, 0x44, 0x46) makes no sound: the stock's crash click and FW89's crash double click are only bus writes |
| [2026-12-13-s66-i2c-generic-read.md](2026-12-13-s66-i2c-generic-read.md) | s66 | The emulator accepts the generic I²C register read (IRQD-clear receive, no CO/LRB checks) that fails on the real S66 PMIC bus: the speaker passed emulation but stayed silent on the phone |
| [2026-12-13-s66-ebu-con-after-cable-boot.md](2026-12-13-s66-ebu-con-after-cable-boot.md) | s66 | EBU_CON after the cable boot is 00000068 on the phone, 0 in the emulator. The phone stays at 26 MHz while the emulator runs at 104 MHz |
| [2026-12-12-host-folder-extraction.md](2026-12-12-host-folder-extraction.md) | el71 | Repeat extraction fails on a directory-backed memory card |
| [2026-12-11-fetch-span-indirect-jumps.md](2026-12-11-fetch-span-indirect-jumps.md) | el71, s75, s68 | Memory timing charges the code after `ldr pc`, `ldm …{pc}`, `mov pc, rN` or `bxj` as fetched, up to the next `b` or the page end: interpreters are overcharged and evict the modelled I-cache too often |
| [2026-12-11-stock-stalls-after-scu-reset.md](2026-12-11-stock-stalls-after-scu-reset.md) | el71, s68 | Resolved by stock controls. With END released, a cleared restart record can select switch-off |
| [2026-12-11-restart-hides-pmic-window.md](2026-12-11-restart-hides-pmic-window.md) | el71, s75, s68 | An SCU_RST_CON restart never trips the PMIC: no window watchdog, every block reset |
| [2026-12-11-stock-temperature-stale.md](2026-12-11-stock-temperature-stale.md) | el71, s75 | Triggered ADC conversions never convert: the stock's board temperature (AMC channel 3) reads a stale code, 243.0 K, whatever `analog.M_0` is, so its transmit temperature state is always 0 |
| [2026-12-11-no-jazelle.md](2026-12-11-no-jazelle.md) | el71, s75, s68 | No Jazelle: BXJ is a BX, JIDR/JOSCR/JMCR are constant 0, CP14 c3/c4 undefined |
| [2026-12-06-sleep-stall-without-data-cable.md](2026-12-06-sleep-stall-without-data-cable.md) | el71, s75, s68 | Without the data cable the stock firmware hangs in its sleep routine (SCCU clock status never changes). **Fixed** in pmb887x-emu 6c57ccee4a (2026-12-12) |
| [2026-12-12-gsm-timer-runs-during-sccu-sleep.md](2026-12-12-gsm-timer-runs-during-sccu-sleep.md) | el71, s75, s68 | The TPU keeps counting (at half rate) during the SCCU sleep: every sleep ends after two frames, TDMOUT is wrong, and the stock resynchronises to the cell every 13–17 s. Blocks T4.3c |
| [2026-12-06-pmic-d1094xx.md](2026-12-06-pmic-d1094xx.md) | el71, s75 | PMIC: no watchdog, power-off, charger, light or interrupt behaviour; no start without END |
| [2026-12-06-battery-adc-fixed.md](2026-12-06-battery-adc-fixed.md) | el71, s75 | Battery and other analog inputs can't change while the phone runs. **Fixed** in pmb887x-emu 2f6ddc8e2e (the BATTERY peripheral; `emu.py --battery`) |
| [2026-12-06-el71-slider-fixed.md](2026-12-06-el71-slider-fixed.md) | el71 | The slider can't be opened or closed |
| [2026-12-06-s68-sd-slot.md](2026-12-06-s68-sd-slot.md) | s68 | The S68 board inherits a card slot the phone doesn't have |
| [2026-12-10-s68-keypad-unfitted-keys.md](2026-12-10-s68-keypad-unfitted-keys.md) | s68 | The S68 board has two keys the phone lacks |
| [2026-12-06-el71-card-detect-polarity.md](2026-12-06-el71-card-detect-polarity.md) | el71 | Card detect is active-low and ignores card power; the EL71's is active-high and only while powered |
| [2026-12-06-s75-w2182-missing.md](2026-12-06-s75-w2182-missing.md) | s75 (sl75, c81) | No W2182 multimedia chip: LCD and I2S wired straight to the SGOLD2, GPIO 87/89 unnamed |
| [2026-12-07-s75-w2182-host-bus.md](2026-12-07-s75-w2182-host-bus.md) | s75 | The W2182 window answers nothing (status never ready, no id, no registers): the GPIO set-up that holds the flash LED off can't be tested |
| [2026-12-12-sim-card-atr-fixed.md](2026-12-12-sim-card-atr-fixed.md) | el71, s75, s68 | The virtual SIM card's ATR is always 3B 10 95: no other TA1 can be presented, so the stock's PPS for other cards can't be traced |
| [2026-12-11-sim-card-ignores-vdd-sim.md](2026-12-11-sim-card-ignores-vdd-sim.md) | el71, s75, s68 | The virtual SIM card answers without its supply: VDD_SIM (PMIC 0x06 bit 4) and the I/O pull-up are not modelled |
| [2026-12-11-mmicif-window-byte-access.md](2026-12-11-mmicif-window-byte-access.md) | s75 | The MMICIF window refuses byte accesses (`min_access_size` 2), so the W2182's index registers can't be read: the stock's chip check fails |
| [2026-12-07-no-write-protected-card.md](2026-12-07-no-write-protected-card.md) | el71, s75 | A read-only drive only sets the SD model's WP switch, never the CSD write-protect bits, so a write-protected card can't be presented |
| [2026-12-06-el71-board-names.md](2026-12-06-el71-board-names.md) | el71 | Slider switch names swapped, [1,6]/[2,6] key names differ from the schematic, HWID comment |
| [2026-12-06-ssd1286-no-id-read.md](2026-12-06-ssd1286-no-id-read.md) | s75 | The SSD1286 model can't be read: R00 gives 0, not the device code |
| [2026-12-06-cfi-flash-instant-operations.md](2026-12-06-cfi-flash-instant-operations.md) | el71, s75 | NOR program and erase finish at once; suspend (0xB0) does nothing |
| [2026-12-06-ebu-flash-write-protect-ignored.md](2026-12-06-ebu-flash-write-protect-ignored.md) | el71, s75 | The BUSCON WRITE bit doesn't protect flash windows, only RAM |
| [2026-12-07-m18-program-regions.md](2026-12-07-m18-program-regions.md) | el71 | The M58PR512LE takes any number of programs into a 1 KiB program region: object and control mode are not modelled (no SR8/SR9) |
| [2026-12-06-sd-card-programs-instantly.md](2026-12-06-sd-card-programs-instantly.md) | el71, s75 | The memory card programs a written block at once and is never busy |
| [2026-12-06-rtc-reseeded-at-reset.md](2026-12-06-rtc-reseeded-at-reset.md) | el71, s75 | The RTC is reseeded from the host at every reset: a set time, the oscillator state and ALARM don't survive **Fixed** in pmb887x-emu 2f6ddc8e2e (2026-12-17) |
| [2026-12-06-builtin-cell-large-llc-frames.md](2026-12-06-builtin-cell-large-llc-frames.md) | el71 (any phone) | Built-in cell: uplink LLC frames over 251 bytes are dropped and XID accepts N201-U 1520, so large IP packets never reach the host |
| [2026-12-06-microphone-input-silent.md](2026-12-06-microphone-input-silent.md) | el71, s75 | The microphone ADC always delivers zeros: recordings and call uplinks are silent |
| [2026-12-06-s75-tch-measurements-invalid.md](2026-12-06-s75-tch-measurements-invalid.md) | s75 | In an unciphered call the S75 reports invalid measurements and its uplink has RXQUAL 7 (EL71, and the S75 with A5/1, are clean) |
| [2026-12-06-amr-call-radio-link-timeout.md](2026-12-06-amr-call-radio-link-timeout.md) | el71, s75 | AMR calls drop on radio link timeout right after assignment; FR and EFR work |
| [2026-12-06-egprs-uplink-tbf-silent.md](2026-12-06-egprs-uplink-tbf-silent.md) | el71 | On an EDGE cell the phone acks its EGPRS uplink assignment but never sends; GPRS attach fails |
| [2026-12-06-no-mmc-card.md](2026-12-06-no-mmc-card.md) | el71, s75 | `--sdcard` presents only SD cards: no MMC or RS-MMC card (QEMU's eMMC model can be attached by hand) |
| [2026-12-06-sd-card-no-read-access-time.md](2026-12-06-sd-card-no-read-access-time.md) | el71, s75 | The emulated card answers reads in 2 clocks although its CSD says 1.5 ms access time |
| [2026-12-06-memory-timing-uncached-nor-copies.md](2026-12-06-memory-timing-uncached-nor-copies.md) | el71, s75 | Memory-timing mode charges copies from uncached NOR like cached SDRAM reads |
| [2026-12-06-s75-panel-strap.md](2026-12-06-s75-panel-strap.md) | s75 | The panel strap on DIF_CS1 reads 000, so the stock (and FW89) take the "unknown panel" fallback |
| [2026-12-16-s75-panel-selection.md](2026-12-16-s75-panel-selection.md) | s75 | PCF8882 and LR38826 profiles both return 000. W2182 selection, backlight and alternate-panel frames remain unverified. |
| [2026-12-06-usart-rate-not-enforced.md](2026-12-06-usart-rate-not-enforced.md) | el71, s75 | Any USART rate works: a host rate mismatch or a lost SET_SPEED can't be seen |
| [2026-12-06-bsp-set-speed-unrecoverable.md](2026-12-06-bsp-set-speed-unrecoverable.md) | any (bsp, @sie-js/serial) | bsp report: a lost SET_SPEED isn't answered, retried or recovered, and the phone then switches off |
| [2026-12-06-bsp-default-speed-ft232r.md](2026-12-06-bsp-default-speed-ft232r.md) | any (bsp) | bsp report: the default 1,625,000 baud can't be made by an FT232R |
| [2026-12-06-memory-timing-uncached-code-fetch.md](2026-12-06-memory-timing-uncached-code-fetch.md) | el71, s75 | Memory-timing mode charges code fetched from uncached NOR like cached code |
| [2026-12-06-afc-no-effect.md](2026-12-06-afc-no-effect.md) | el71, s75 | The AFC output doesn't pull the reference: carriers are always exact |
| [2026-12-06-tpu-tx-decoders.md](2026-12-06-tpu-tx-decoders.md) | el71, s75 | TPU decoder codes 19–22 and RF triggers 48/49 of the stock's transmit window do nothing |
| [2026-12-06-gptu-tick-rate.md](2026-12-06-gptu-tick-rate.md) | el71 (hardware), el71, s75 | GPTU0's T2A reload period on hardware is a quarter of the model's: GPTU clock at 104 MHz or a 16-bit reload, open |
| [2026-12-06-ac-tx-reads-low-under-usart.md](2026-12-06-ac-tx-reads-low-under-usart.md) | el71, s75 | AC_TX reads low while USART0 owns it, so "follows TX" accessory lines read 0 |
| [2026-12-06-ebu-sdram-timing-not-modelled.md](2026-12-06-ebu-sdram-timing-not-modelled.md) | el71, s75 | The SDRAM controller and bus timings are not modelled |
| [2026-12-06-s75-mp3-playback-halts.md](2026-12-06-s75-mp3-playback-halts.md) | s75 | Stock MP3 playback halts the firmware |
| [2026-12-07-s75-loudspeaker-gain-not-captured.md](2026-12-07-s75-loudspeaker-gain-not-captured.md) | s75, s68 | The WAV capture doesn't follow the loudspeaker gain (PMIC 0x50), and equal settings vary by 2–4 dB: the S75's volume can't be checked |
| [2026-12-10-tpu-access-before-clock.md](2026-12-10-tpu-access-before-clock.md) | el71, s75 | A TPU register write before TPU_CLC switches the module on is taken; on both phones it is a data abort |
| [2026-12-10-sdram-self-refresh.md](2026-12-10-sdram-self-refresh.md) | el71, s75, s68 | SDRAM self-refresh isn't modelled: the status bits always read 1 and SDRAM stays accessible |
| [2026-12-10-cpu-clock-change-time.md](2026-12-10-cpu-clock-change-time.md) | el71 | Idle CPU clock switches break GPRS after a call on the built-in cell (time across CPU rate changes) |
| [2026-12-10-vvfat-delete-needs-next-write.md](2026-12-10-vvfat-delete-needs-next-write.md) | el71, s75 | A file deleted on a directory card (vvfat) stays in the host directory until the phone's next write |
| [2026-12-10-cell-pacch-assignment-after-ccch-access.md](2026-12-10-cell-pacch-assignment-after-ccch-access.md) | el71 (any phone) | Built-in cell: a downlink assignment goes on the PACCH within T3192 of the last downlink TBF even after the phone has made a CCCH packet access and left the channel; the phone never hears it (a distant server's SYN-ACK cost 6.5 s; minor since FW89 keeps the cell's T3192, 2026-12-11) |
| [2026-12-11-rx-level-and-noise-fixed.md](2026-12-11-rx-level-and-noise-fixed.md) | el71, s75, s68 | The one cell is always at −60 dBm and the noise scales with the receive gain: a receive gain 48 dB too low still finds the cell (the owner's S75 found none) |
| [2026-12-11-cell-uplink-assignment-to-unassigned-tfi.md](2026-12-11-cell-uplink-assignment-to-unassigned-tfi.md) | s75, el71 (any phone) | Built-in cell: a PACKET UPLINK ASSIGNMENT is addressed by the TFI of a downlink TBF whose assignment is still pending (or was lost); the phone drops it and waits for T3168 |
| [2026-12-11-el71-card-boot-hang.md](2026-12-11-el71-card-boot-hang.md) | el71 | The owner's EL71 card boot stops between FW89's banner and the `tick:` line; the emulator (same flash patches, other flash part) boots through. **Closed 2026-12-12:** not a gap; reproduced on an SDHC card image (Evgr's 10541, boot-handover.md fact 36) |
| [2026-12-12-dmac-mem2mem-zero-time.md](2026-12-12-dmac-mem2mem-zero-time.md) | el71, s75 | PL080 memory-to-memory transfers finish the moment they start and don't share the bus: DMA blit timings are upper bounds |
| [2026-12-11-sim-card-waits-for-rxb.md](2026-12-11-sim-card-waits-for-rxb.md) | el71, s75, s68 | The virtual SIM card sends its next byte only after RXB is read: a slow reader never overruns, as it would with a real card |
| [2026-12-11-no-power-control-orders.md](2026-12-11-no-power-control-orders.md) | el71, s75 | The built-in cell has fixed power orders. The paired Osmocom network now orders changes |
| [2026-12-10-s68-flash-second-die.md](2026-12-10-s68-flash-second-die.md) | s68 | The S68 is modelled with one 64 MiB flash chip on CS0; the owner's S68 has two 32 MiB dies, CS0 and CS2 (confirmed on hardware) |
| [2026-12-14-el71-flash-chip-intel.md](2026-12-14-el71-flash-chip-intel.md) | el71 | The emulated EL71 always has the ST 0020:8819 flash; the owner's has the Intel 0089:887E, which no emulated run covers |
| [2026-12-14-m18-rewrite-of-programmed-a-half.md](2026-12-14-m18-rewrite-of-programmed-a-half.md) | e71, el71, s68 | A buffered program over an A half that already holds data completes at once; on the tester's E71 it timed out and left FFS_0 read only |
| [2026-12-15-e71-no-brf6150.md](2026-12-15-e71-no-brf6150.md) | e71 | The bsp's `siemens-e71` has no BRF6150, though the E71 schematic has the EL71's wiring; FW89's Bluetooth can't be tested on the E71 |
| [2026-12-15-s75-s68-no-brf6150.md](2026-12-15-s75-s68-no-brf6150.md) | s75, s68 | The bsp's S75 and S68 have no BRF6150, and their stock firmware never starts Bluetooth in the emulator, so there is no stock start to trace; FW89's Bluetooth can't be tested on them |
| [2026-12-17-s66-rtc-reseeded-at-reset.md](2026-12-17-s66-rtc-reseeded-at-reset.md) | s66 | The PMB8875's RTC is reset at every start as on the SGOLD2: the oscillator, a set time and ALARM never survive **Fixed** in pmb887x-emu 2f6ddc8e2e (2026-12-17) |
| [2026-12-17-sgold-s29ws256n-autoselect.md](2026-12-17-sgold-s29ws256n-autoselect.md) | s66 | S66v34 stops at its AMD autoselect with the S29WS256N, where the C75 stock runs (maybe the stock)|
| [2026-12-18-host-serial-speed-not-modelled.md](2026-12-18-host-serial-speed-not-modelled.md) | all | The host side of the serial port has no speed: a host and phone at different speeds still talk, and autobauding always finds 115200 |
| [2026-12-18-usart-rx-request-only-on-arrival.md](2026-12-18-usart-rx-request-only-on-arrival.md) | cx70 (SGOLD stocks) | RX requests come only when a byte arrives; the stock's one-byte handler, taken late, leaves bytes in the FIFO and its answers lag a line at fixed speeds |
| [2026-12-18-s65-s66-stock-data-abort.md](2026-12-18-s65-s66-stock-data-abort.md) | s65, s66 | The S65 and S66 stocks stop with a data abort (A0825598 / A08255B4) about 10 s after start |
| [2026-12-19-camera-cif.md](2026-12-19-camera-cif.md) | el71 | CIF ID reads zero and capture cannot start |

Not a gap: older automation scripts use `PMB887X_KEYSEQ`, which the current emulator no longer
supports; the scripts are outdated.

Not a gap: [2026-12-10-cell-network-closes-host-on-phone-data.md](2026-12-10-cell-network-closes-host-on-phone-data.md)
blamed slirp for ending the host connection when the phone sent data during a GPRS download;
the data was the browser's own TLS close_notify, sent when its fetch timer (started with the
fetch, not with the request) ran out. Fixed in FW89; the file says how it was found.
