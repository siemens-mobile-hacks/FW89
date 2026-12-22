# A pin's own output no longer raises its external interrupt

pmb887x-emu 631b8405c5 (2026-12-21), EL71. The gpio suite of FW89's HAL tests
drives GPIO 39 (MMCI_DAT1) as a manual output with its input function on ALT2,
which is EXTI1, and expects an interrupt for each edge. None comes:

    not ok 381 - gpio: a rising edge calls the handler
    not ok 385 - gpio: a falling edge calls the handler

It passed on 2026-12-20 with the emulator of that day. FW89's pin and interrupt
code and the suite are unchanged since. Reading the driven level back still
works, so only the way from the pad to the SCU's EXTI input is missing. The
likely change is QEMU's "pmb887x: route GPIO pads through pin nets"
(f89bb4dc60, 2026-12-20): not confirmed by a build without it.

Reproduce: `CHECK_BOARDS=el71 CHECK_TESTS=haltest scripts/check.sh emu`, or in
any payload: GPIO_PIN39 = input ALT2, manual, output, then toggle DATA with
EXTI1 set to both edges in SCU_EXTI_EDGE and watch SCU_EXTI1_SRC's SRR bit.

The pin's own input path seeing the level it drives is what the bsp's
unit/keypad/scan.c relies on for the keypad inputs. Whether a handset's pin 39
does the same has not been measured.
