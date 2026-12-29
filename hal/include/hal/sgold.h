/* SPDX-License-Identifier: MIT */
/* S66 diagnostic display. See doc/hw/sgold-s66-peripherals.md. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <board.h>
#include <hal/dif.h>

/* The battery, the board temperature and the vibrator work as on the S66 on every SGOLD phone with a
 * board (doc/hw/sgold-board-facts.md, facts 27-29). A phone without one has no known EELITE. */
static inline bool hal_sgold_measures(void) {
	return fw89_board()->eelite != 0;
}

/* The panel fitted to this phone, found by hal_sgold_display_init() from the straps the stocks
 * read; before that, the board's usual one. code: the stocks' number of the display type
 * (doc/hw/sgold-small-panels.md). */
struct hal_sgold_panel {
	uint8_t code, width, height;
	const char *name;
};
const struct hal_sgold_panel *hal_sgold_panel(void);
/* The phone's contrast setting (EEFULL 5007), before the init; 7F otherwise. */
void hal_sgold_display_contrast(uint8_t value);
bool hal_sgold_display_init(void);
/* Lets the DMA controller send the pixels from then on: the interrupts must work. */
bool hal_sgold_display_dma(void);
/* An area with the bridge locked; stride 0 repeats one row. */
bool hal_sgold_display_write(unsigned x, unsigned y, unsigned w, unsigned h,
        const uint16_t *pixels, unsigned stride);
/* The same without a gap between the rows. Returns when the transfer has started: pixels stay
 * untouched and done comes, from the interrupt, when the panel has them. The lock may be given back
 * before that, it then waits for the end. Pixels outside the SDRAM go before the return, with done.
 * An error returned: done isn't called. */
int hal_sgold_display_write_async(unsigned x, unsigned y, unsigned w, unsigned h,
        const uint16_t *pixels, hal_dif_done_fn done, void *arg);
/* Stops a transfer that doesn't end, without done; false: there was none. */
bool hal_sgold_display_cancel(void);
/* A black frame and the stock's switch-off of the panel, the 132x176 ones left in reset; writes
 * fail afterwards. False: a DIF timeout, or a panel without one (the CX75's and M75's). */
bool hal_sgold_display_can_off(void);
bool hal_sgold_display_off(void);
/* The panel's reduced mode, which keeps the picture and takes frames, with the bridge locked;
 * sleeps. False: a DIF timeout, or a panel without one. */
bool hal_sgold_display_can_reduce(void);
bool hal_sgold_display_reduced(bool on);
/* The registers this phone's stock sends its panel again every few seconds, under the bridge's lock
 * like a frame. -ENOTSUP: it sends this panel none; -EAGAIN: not in the panel's present mode. */
int hal_sgold_display_refresh(void);
/* The display and the bridge as they are set up, for a program that takes them over running: the
 * updater (os/updater) gives it to hal_sgold_display_adopt() instead of the init. Read it with the
 * bridge locked. */
uint32_t hal_sgold_display_state(void);
void hal_sgold_display_adopt(uint32_t state);
bool hal_sgold_light(bool on);
/* The keypad's light is on, and the motor: neither lets the phone sleep (platform/cpu). */
bool hal_sgold_keypad_lit(void);
bool hal_sgold_motor_on(void);
/* The EBU's clock from the AHB, as the stocks keep it from their start's end on, and not from the PLL
 * behind it: the sleep takes the AHB, and with it the EBU, to the oscillator (doc/hw/sgold-sleep.md).
 * Both are 104 MHz; not at 208 MHz, where hal_clock_run() puts the EBU back on the PLL first. */
void hal_sgold_ebu_follow_ahb(void);
/* Both sinks at pwm, 1..HAL_SGOLD_LIGHT_PWM_MAX (the stocks' 100 %), 0: off. While lit, a new
 * level writes only the two sinks, as the stocks' fade does (doc/hw/backlight.md fact 10). */
#define HAL_SGOLD_LIGHT_PWM_MAX 0x50u
/* The display's and the keypad's light, off together. */
bool hal_sgold_light_levels(unsigned display, unsigned keypad);
bool hal_sgold_light_pwm(unsigned pwm);
/* The keypad's sink off while follow is false, whatever the light's level; else at that level. */
bool hal_sgold_light_keypad(bool follow);

/* A phone that matched no board and runs on a copy of the nearest one (doc/hw/sgold-generic.md):
 * whether this one does, the SDRAM size the boot probe found for it, and a line for the start-up
 * log of what was detected and what was assumed ("" otherwise). */
bool hal_sgold_generic(void);
void hal_sgold_ram_probed(uint32_t bytes);
/* What the display found on such a phone: the bridge (enum fw89_bridge), its mode, the panel.
 * Ignored when the nearest board is the same model. */
void hal_sgold_generic_bridge(uint8_t bridge, bool wide, uint8_t panel);
size_t hal_sgold_generic_text(char *buf, size_t size);

/*
 * The S66 family's S1D13716 and the CX75's and M75's S1D13732, shared by the panel and the card
 * controller
 * (doc/hw/sgold-s66-card.md facts 1-10). The display takes the lock around each whole panel
 * update. The card driver works in sessions: begin takes the lock and puts the bridge in the
 * state the stock has between frames, end restores the display's state and releases it.
 * Register accesses are only valid inside a session. begin returns false, holding nothing,
 * until hal_sgold_display_init has brought the bridge up.
 */
void hal_s66_bridge_lock(void);
void hal_s66_bridge_unlock(void);
bool hal_s66_bridge_begin(void);
/* The same on any phone with a bridge, the S1D13716's 8-bit registers too: hal/src/camera/. */
bool hal_sgold_bridge_begin(void);
/* Yield between polls or blocks. Even on failure the caller still owes one end. */
bool hal_s66_bridge_yield(uint32_t ms);
void hal_s66_bridge_end(void);
bool hal_s66_bridge_read(uint16_t addr, uint16_t *value);
bool hal_s66_bridge_write(uint16_t addr, uint16_t value);
/* n >= 1 bytes through one register, such as the card's FIFO. Reading needs a bridge whose register
 * 0000 has bits 1-0 at 2 or more. */
bool hal_s66_bridge_write_bytes(uint16_t addr, const uint8_t *bytes, unsigned int n);
bool hal_s66_bridge_read_bytes(uint16_t addr, uint8_t *bytes, unsigned int n);
/*
 * The S1D13732's clock and PLL as the stock starts and stops them for its card controller and the
 * camera, inside a session: awake while one of them needs it. Only registers 0000-0018 answer while it
 * is asleep. False: no such bridge, or it didn't answer.
 */
enum hal_bridge_user {
	HAL_BRIDGE_CARD = 1,
	HAL_BRIDGE_CAMERA = 2,
};
bool hal_bridge_wake(enum hal_bridge_user user);
void hal_bridge_sleep(enum hal_bridge_user user);
bool hal_bridge_awake(void);
#ifdef FW89_S66_RAM_LIGHT
bool hal_s66_light_armed(void);
#endif
#ifdef FW89_S66_PULSE
bool hal_s66_light_pulse(void);
#endif
/* Returns whether the identified PMIC accepted the three-byte request. */
bool hal_sgold_power_off(void);

/* SK65 diagnostic keyboard expander, doc/hw/sgold-sk65.md. */
bool hal_sk65_init(void);
bool hal_sk65_read(uint8_t events[16]);
bool hal_sk65_ru(void);

/* The PMIC's IDENTIFICATION and TURNOFF_REASON as the first contact found them, before the stock's start
 * values were written; makes that contact if there was none. False for an identity FW89 doesn't know. */
#define HAL_SGOLD_PMIC_TURNOFF 0x05
bool hal_sgold_pmic_start(uint8_t *id, uint8_t *turnoff, bool *turnoff_read);
/* Any register; reading some has effects (doc/hw/pmic.md). */
bool hal_sgold_pmic_read(uint8_t reg, uint8_t *value);

/* The D1094's charger registers through the S66's polled transfer (hal/src/pmic/sgold_pmic.c,
 * doc/hw/sgold-s66-charging.md): read 0x00-0x04, 0x07 and 0x10; write IRQ_MASK_1 = 0x0A, IRQ_MASK_2 =
 * 0x40 and CHARGE_CONTROL with bits 0, 1, 2, 4, 5 and 7 only (never bit 3). False for anything else or a failed
 * transfer. */
bool hal_sgold_pmic_charger(uint8_t reg, uint8_t *value, bool read);

/* The Bluetooth controller's reset on the phones that have one: register 0x58, 0x06 lets it run, 0x02
 * holds it (doc/hw/bluetooth-stock.md, "BlueMoon start"). 0, -ENODEV elsewhere or -EIO. */
int hal_sgold_pmic_bluetooth(bool run);
/* At the start of the phone, as the stocks: the BlueMoon's wake-up line low, whatever ran before left
 * there. The PMIC's start image has it in reset already. */
void hal_sgold_bluetooth_hold(void);

/* The SIM card's supply, the stock's whole values: SUPPLY_VOLTAGE_2 = 0E, then SUPPLY_ENABLE_1 =
 * the board's own value with bit 4 on; off is that value alone. 0 or -EIO; both registers as read
 * afterwards, -EIO when they can't be read. */
int hal_sgold_pmic_sim(bool on, int16_t *enable, int16_t *voltage);

/* The RF supplies, the stocks' values: SUPPLY_VOLTAGE_3 = 00 (PMB6270) or 02, 0A (a Hitachi chip)
 * and SUPPLY_ENABLE_3 = 21, 23 (on) or 20 (off). 0, -ENODEV on a phone no board knows, or -EIO. */
int hal_sgold_pmic_rf(bool on, bool hitachi);

/* Whether this phone's way to the loudspeaker is known (R65_SPEAKER; not on one no board knows). */
bool hal_sgold_has_speaker(void);
/* That way, as the board's stock switches it (doc/hw/sgold-board-facts.md facts 30-33). The DAC runs in the 16 kHz family
 * (PCM), or the 32 kHz one with khz32 (the DSP synth, doc/hw/sgold-s66-dsp.md "Stock MIDI"). */
bool hal_s66_speaker(bool on);
/* The stock's volume steps there (fact 34): register 50's code at each, 1.5 dB of attenuation a code,
 * the loudest last. Their number; 0 without a known speaker. */
unsigned int hal_sgold_speaker_steps(const uint8_t **gain);
/* Takes one of them, 0 the quietest, for the next start and at once while the speaker is on; past the
 * last is the last. False on a bus error. */
bool hal_sgold_speaker_step(unsigned int step);
bool hal_s66_speaker_rate(bool on, bool khz32);
/* The recorder's way from the microphone in the PMIC, its supply included, as the stock's routing script
 * switches it (doc/hw/sgold-board-facts.md fact 38). wide: the converter at 16 kHz, where every stock has
 * it at 8. Nothing may play meanwhile. */
bool hal_sgold_microphone(bool on, bool wide);
/*
 * A request of the stock's routing script (platform/dsp/sgold_call.c), which nothing else that
 * plays or records may overlap. begin reads the PMIC's type, switches the codec's pins on and gives
 * the registers from 40 as last written; write takes one of those registers, which the PMIC keeps
 * after three tries or not at all; supply is the microphone's (fact 38); end parks the pins. False
 * on a bus error.
 */
#define HAL_SGOLD_AUDIO_REGS 0x1D
bool hal_sgold_route_begin(uint8_t shadow[HAL_SGOLD_AUDIO_REGS]);
bool hal_sgold_route_write(uint8_t reg, uint8_t value);
bool hal_sgold_route_supply(bool on);
void hal_sgold_route_end(void);
/* Logs a request's result with the registers read back. */
void hal_sgold_route_log(const char *what, int ret);
/* The stock's key click on the PMIC's click generator; false without a known speaker or on a bus
 * error. */
bool hal_sgold_key_click(void);
