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

/* Bit 2's resource: the timer runs at the stock's 50 Hz with the output low. 0 or a
 * negative errno. */
int hal_ringin_hold(void);
/* The resource is given up: the timer stops and the pin is back as it was. */
void hal_ringin_release(void);
/*
 * A ringer note while the resource is held: a square wave of `hz` (below 25000), half the time
 * high (the stock's pasic_RingerControl, doc/hw/srt.md); 0 is silence. The PMIC's
 * RINGIN routing and gain are the caller's (hal_pmic_script_write).
 */
void hal_ringin_note(unsigned int hz);

/* The crash melody needs finer steps than the SRT player. Held, 1000 to 6000 Hz. */
void hal_ringin_precise_note(unsigned int hz);
bool hal_ringin_held(void);

/* Play once with the ringer held and routed. Panic never sleeps or takes locks. */
#define HAL_RINGIN_CRASH_GAIN 0x2Au /* 21 dB below the code a rising ring tone starts at (srt.md fact 15) */
void hal_ringin_crash(bool panic);
