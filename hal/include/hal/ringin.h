/* SPDX-License-Identifier: MIT */
/*
 * The ringer input's PWM: CAPCOM1's compare channel 5 on PM_RINGIN (doc/hw/audio-scripts.md
 * fact 51, doc/hw/srt.md). The stock's PASIC starts it when a write first sets bit 2 of
 * MONO_CONTROL or STEREO_CONTROL and stops it when the last write clears it; its SRT tone
 * player changes the period for each ringer note.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Bit 2's resource: the timer runs at the stock's 51.2 ms period with the output low. 0 or a
 * negative errno. */
int hal_ringin_hold(void);
/* The resource is given up: the timer stops and the pin is back as it was. */
void hal_ringin_release(void);
/*
 * A ringer note while the resource is held: a square wave of `note` x 1.024 ms period, half the
 * time high (the stock's pasic_RingerControl, doc/hw/srt.md); `note` 0 is silence. The PMIC's
 * RINGIN routing and gain are the caller's (hal_pmic_script_write).
 */
void hal_ringin_note(unsigned int note);
