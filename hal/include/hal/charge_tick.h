/* SPDX-License-Identifier: MIT */
/*
 * The stock's OS tick for charging (doc/hw/charging.md facts 55, 69-75; D107): GPTU1 T2A
 * overflowing every 60/13 ms, the TDMA frame. Its interrupt converts the battery on the slots asked
 * for and switches PM_CHARGE_UC for the pulsed path in whole ticks, as the stock's pulse timer
 * does. Runs only while started (a charger is in).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define HAL_CHARGE_TICK_NUM 60000u /* one tick, us, as NUM / DEN */
#define HAL_CHARGE_TICK_DEN 13u

/* Measures GPTU1 against the STM once, then starts the tick. 0 or a negative errno. */
int hal_charge_tick_start(void);
/* Stops the tick and the pulses; PM_CHARGE_UC is left as it is. */
void hal_charge_tick_stop(void);
/* Waits at most timeout_ms for a queued sample; false on a timeout or a stopped tick. *tick: ticks
   since the start. */
bool hal_charge_tick_wait(uint32_t *tick, uint32_t timeout_ms);
/* The tick's GPTU1 clock as measured, Hz; 0 before the first start. */
uint32_t hal_charge_tick_hz(void);

/*
 * The pulsed path: PM_CHARGE_UC high for on ticks, then low for off ticks, repeated from the next
 * tick on, starting with the on phase. off 0: high, no off phase (fact 55, duty 96 and above).
 * on 0: the pulses stop and PM_CHARGE_UC goes low. A change of off alone takes effect at the next
 * edge, as the stock re-arms its timer.
 */
void hal_charge_pulse(unsigned int on, unsigned int off);
/*
 * How the SGOLD stocks' pulses differ (doc/hw/sgold-s66-charging.md fact 15), set once before the first pulse.
 * off_first: every hal_charge_pulse() with an off phase starts it at the next tick, whatever the
 * level was. every (0 never): once in so many ticks an off phase shorter than rest ticks lasts rest,
 * which leaves the battery a moment without current.
 */
void hal_charge_pulse_form(bool off_first, unsigned int rest, unsigned int every);
/* Stops the pulses and leaves PM_CHARGE_UC high or low, in one step. */
void hal_charge_pulse_stop(bool high);
/* A crash: the pulses stop and PM_CHARGE_UC goes low, if FW89 has driven it (doc/hw/pmic.md fact 38), and
   stays low until the reset, whatever is asked for after it.
   True when it was high. */
bool hal_charge_crash_stop(void);

/*
 * Battery conversions in the tick's interrupt, before it switches the level, so each one ends
 * the tick it measures. Slot k of a lap of lap ticks converts when bit k of mask is set; the tick
 * counts slots from its start. on false: none. The mask is copied.
 * The tick is as long as a GSM frame, so a tick that meets a transmit burst would meet every one:
 * after such a sample one tick is 2 ms short, which moves the next samples out of the burst.
 */
#define HAL_CHARGE_LAP_MAX 96u
void hal_charge_tick_sampling(const uint32_t *mask, unsigned int lap, bool on);

struct hal_charge_sample {
	uint32_t tick;      /* the tick whose end it measured */
	uint16_t normal, inverted;
	int16_t err;        /* 0, or the conversion's errno (-EBUSY: a thread was converting) */
	bool level;         /* in a pulse: PM_CHARGE_UC was high during the tick */
	bool burst;         /* a transmit burst overlapped the conversion (hal_tpu_transmitting()) */
	uint32_t since_off; /* ticks since PM_CHARGE_UC last fell, after a pulse or a steady current;
	                       0 while it is high; UINT32_MAX never high */
};

/* Takes up to max queued samples, oldest first; *lost gets those dropped since the last call. */
unsigned int hal_charge_tick_samples(struct hal_charge_sample *out, unsigned int max,
        unsigned int *lost);

struct hal_charge_pulse_state {
	bool running; /* pulses are being generated */
	bool level;   /* PM_CHARGE_UC high now */
	uint32_t since_off; /* ticks since the last falling edge; UINT32_MAX none yet */
};

void hal_charge_pulse_state(struct hal_charge_pulse_state *s);
