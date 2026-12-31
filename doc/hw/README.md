# Hardware facts

What FW89 knows about the hardware and about how the stock firmware drives it, one file per topic.
Code that depends on a fact cites the file and the fact's number, so numbers never change: a dropped
fact leaves a gap, a new one takes the next number.

[driver-status.md](driver-status.md) sums up where FW89's drivers stand on each phone.

## Rules

- **Facts only** ([../decisions.md](../decisions.md) D14).
  - Write down what the hardware needs: register order, values, delays, command formats, which pins
    do what.
  - Never write how the stock firmware's code is structured, and never copy decompiled code.
- **Every fact names its source:**
  - Ghidra (program `/es89/EL71`, function and address);
  - a disassembly (file and address);
  - a hwdb or bsp file (path and line);
  - a service schematic (file, PDF page, sheet) or a datasheet (title and page);
  - an emulator trace (command line);
  - a log or an observation from a physical phone.
- **Say how sure you are:**
  - *verified* — seen working; say whether in the emulator or on hardware;
  - *from stock code* — read in the stock firmware or in a trace of it, not yet tried;
  - *schematic* — drawn in the service schematic, not yet tried;
  - *inference* — concluded, not seen.
- **Board differences:** a fact that differs between phones gets a row per phone (`el71`, `s75`).

## Template

```markdown
# <Topic>

One or two sentences: what this file covers.

## Summary
What FW89 has to do.

## Facts
| # | Fact | Phones | Source | Confidence |
|---|---|---|---|---|
| 1 | … | el71, s75 | Ghidra /es89/EL71 FUN_a07fd628 @ A07FD640 | from stock code |

## Sequence
Step-by-step, where order matters.

## Open questions
```

## Index

### Phones and boards

| File | What |
|---|---|
| [platform.md](platform.md) | the chips, the memory map, the phone families, register documentation |
| [board-el71.md](board-el71.md), [board-e71.md](board-e71.md), [board-s75.md](board-s75.md), [board-s68.md](board-s68.md), [board-c81.md](board-c81.md) | the five PMB8876 boards: schematic facts, pins, differences |
| [coverage.md](coverage.md) | every phone's hardware against FW89's drivers: what is supported, what is missing |
| [driver-status.md](driver-status.md) | FW89's drivers per phone, and what was seen on real phones |
| [schematics.md](schematics.md) | index of the service schematics, how to read them |
| [stock-firmware.md](stock-firmware.md) | structure of the stock EL71 firmware: tasks, boot order, where components lie |
| [firmware-versions.md](firmware-versions.md) | stock versions, their audio scripts and DSP streams, which ones FW89 accepts |

### Start, clocks and CPU

| File | What |
|---|---|
| [boot-handover.md](boot-handover.md) | the state the bootcore leaves, hardware ID |
| [uart-boot.md](uart-boot.md) | booting over the serial cable: boot ROM and preloader |
| [clocks.md](clocks.md) | PLL, clock domains, sleep modes |
| [sgold-sleep.md](sgold-sleep.md) | the SGOLD's deep sleep, all 16 stocks |
| [ebu-sdram.md](ebu-sdram.md) | external bus: flash timings and SDRAM |
| [watchdog.md](watchdog.md) | the SCU watchdog and the PMIC's |
| [interrupts.md](interrupts.md), [timers.md](timers.md) | vectors, VIC, FIQ; system tick and clock source |
| [rtc.md](rtc.md) | the real-time clock |
| [alarm-stock.md](alarm-stock.md) | the stock's alarm clock, its start by the RTC, time zones and summer time |
| [dma.md](dma.md) | DMA channels, the shared request line, USART1's transmitter |

### Flash and card

| File | What |
|---|---|
| [flash-and-boot.md](flash-and-boot.md) | the stock's flash layout |
| [nor-flash.md](nor-flash.md), [flash-chips.md](flash-chips.md) | commands, partitions, protection; the dies the stocks know and their timings |
| [s75-flash-boot.md](s75-flash-boot.md) | the S75's Intel and Spansion dies at a cold boot |
| [eefull-write.md](eefull-write.md) | writing an EEPROM block the stock's way |
| [exit-crashlog.md](exit-crashlog.md) | the stock's crash and turn-off log |
| [imei.md](imei.md) | where the IMEI is and how it is read |
| [mmci.md](mmci.md), [el71-card-startup.md](el71-card-startup.md) | the memory card; the stock's start with large clusters |

### Display, lights, keys and camera

| File | What |
|---|---|
| [display.md](display.md) | the DIF, pixel DMA, the panels and their sequences |
| [w2182.md](w2182.md), [s75-s68-panels.md](s75-s68-panels.md) | the S75's multimedia chip; the panel variants |
| [backlight.md](backlight.md) | how each phone lights its display and keypad |
| [flashlight.md](flashlight.md) | the flash LED as a torch: which phones, how the stock switches it, what FW89 needs |
| [keypad.md](keypad.md), [el71-key-latency.md](el71-key-latency.md) | keypad, END, slider, key codes; key-to-screen time |
| [vibra.md](vibra.md) | the vibration motor |
| [torch-control.md](torch-control.md) | stock flashlight switches and shared boost |
| [camera-stock.md](camera-stock.md), [camera-sensors.md](camera-sensors.md) | camera hardware; the sensors' frame timing |
| [s75-camera.md](s75-camera.md) | S75 camera register trace |
| [stock-video-rotation.md](stock-video-rotation.md) | how the stock's player rotates video |
| [stock-media-player.md](stock-media-player.md) | what the stock player's keys do |

### Power

| File | What |
|---|---|
| [pmic.md](pmic.md), [pmic-stock-writes.md](pmic-stock-writes.md) | the PMIC; every register value the stocks write |
| [battery.md](battery.md) | battery voltage, calibration, temperature, the gauge's curves |
| [charging.md](charging.md) | charger detection, the charging algorithm, the start reason |
| [charging-overvoltage.md](charging-overvoltage.md) | **open safety issue**: battery overvoltage while charging |

### Audio and DSP

| File | What |
|---|---|
| [dsp-boot.md](dsp-boot.md), [dsp-memory-map.md](dsp-memory-map.md) | starting the DSP with the stock's stream; its memory |
| [dsp-audio-el71.md](dsp-audio-el71.md), [dsp-audio-s75.md](dsp-audio-s75.md) | the DSP's sound commands |
| [audio-scripts.md](audio-scripts.md) | the stock's routing scripts and their interpreter |
| [dsp-midi.md](dsp-midi.md), [srt.md](srt.md) | MIDI synthesis; ring and signal tones |
| [dsp-aac-el71.md](dsp-aac-el71.md) | where the stock decodes AAC |
| [stock-playback.md](stock-playback.md) | how the stock keeps music playing: buffers, tasks, empty buffers, next to FW89's |

### Serial, USB, Bluetooth and infrared

| File | What |
|---|---|
| [obex-stock.md](obex-stock.md) | the parameters of the stock's OBEX server, with its checksum |
| [usart.md](usart.md), [usart-speed.md](usart-speed.md) | the serial port; speed changes with `AT+IPR` |
| [accessory.md](accessory.md), [sgold-accessory.md](sgold-accessory.md) | telling accessories apart on the connector |
| [usb.md](usb.md) | the USB controller and connector sequence |
| [bluetooth.md](bluetooth.md), [bluetooth-stock.md](bluetooth-stock.md) | the controller's UART and sleep; the stock's set-up on every phone |
| [bluetooth-a2dp-patch.md](bluetooth-a2dp-patch.md) | how a patch for the stock plays to a headset, and what FW89 can learn from it |
| [irda.md](irda.md) | the infrared port |

### GSM and SIM

| File | What |
|---|---|
| [gsm-l1.md](gsm-l1.md) | layer 1: timing, TPU, interrupts |
| [gsm-l1-dsp.md](gsm-l1-dsp.md) | layer 1: the DSP's commands and results |
| [gsm-l1-rf.md](gsm-l1-rf.md), [gsm-l1-rf-bright6pla.md](gsm-l1-rf-bright6pla.md) | the transceivers |
| [gsm-l1-calibration.md](gsm-l1-calibration.md) | the calibration blocks |
| [gsm-l1-sgold.md](gsm-l1-sgold.md) | layer 1 on the PMB8875 |
| [sgold-gprs-capability.md](sgold-gprs-capability.md) | S65 and C75 GPRS multislot class selection and assignment checks |
| [gsm-call.md](gsm-call.md) | the stock's call control |
| [gsm-layer3.md](gsm-layer3.md) | the stock's radio resource and mobility management: causes, counters and timers |
| [radio-capabilities.md](radio-capabilities.md) | what the stock announces to the network |
| [sim.md](sim.md) | the SIM's supply, activation and protocol |
| [stock-sim.md](stock-sim.md) | what the stock does with the card: PIN codes, fixed dialling, clock stop, files, names, toolkit |
| [stock-sms-ussd.md](stock-sms-ussd.md) | the stock's sorting and sending of SMS, USSD from the network, limits of hold and tones |

### Java

| File | What |
|---|---|
| [stock-java.md](stock-java.md) | the stock's Java VM |
| [stock-organizer.md](stock-organizer.md) | the stock's ringtone switch, appointments and birthdays |

### SGOLD phones (PMB8875)

| File | What |
|---|---|
| [sgold-board-facts.md](sgold-board-facts.md), [sgold-hwid.md](sgold-hwid.md), [sgold-generic.md](sgold-generic.md) | the boards; the hardware check; phones without a board |
| [sgold-startup.md](sgold-startup.md), [sgold-s66-clocks.md](sgold-s66-clocks.md), [sgold-208-evidence.md](sgold-208-evidence.md) | start-up, clocks, 208 MHz |
| [sgold-flash.md](sgold-flash.md), [sgold-ffs.md](sgold-ffs.md) | flash layouts, the stock file systems |
| [sgold-small-panels.md](sgold-small-panels.md), [sgold-r65-peripherals.md](sgold-r65-peripherals.md), [sgold-sirius.md](sgold-sirius.md), [sgold-s66-peripherals.md](sgold-s66-peripherals.md) | displays and keys |
| [sgold-s66-power.md](sgold-s66-power.md), [sgold-s66-charging.md](sgold-s66-charging.md) | battery, restart, charging |
| [sgold-s66-dsp.md](sgold-s66-dsp.md), [sgold-s66-card.md](sgold-s66-card.md) | the DSP; the memory card's controller |
| [sgold-camera-sensors.md](sgold-camera-sensors.md) | the cameras of the SGOLD phones: who has which sensor, modes, light |
| [sgold-camera-s1d13716.md](sgold-camera-s1d13716.md), [sgold-camera-s1d13732.md](sgold-camera-s1d13732.md) | the camera side of the two bridges |
| [sgold-sk65.md](sgold-sk65.md) | the SK65 |
| [sl65-slider.md](sl65-slider.md) | the SL65's slider |
| [sgold-stock.md](sgold-stock.md), [sgold-ui-speed.md](sgold-ui-speed.md) | the stocks in the emulator; UI speed |
