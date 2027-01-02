/* SPDX-License-Identifier: MIT */
/* SGOLD charging supervision (sgold_charge.c), driven by sgold_powerd.c's thread. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <platform/power.h>
#include <powerd/powerd.h>

/* The machine in the board's form and the sampler thread; a board that doesn't charge keeps "none". */
struct fakes;
int sgold_charge_init(const struct fakes *fakes);
/* The supply as the supervision sees it, settled. */
enum power_charger sgold_charge_charger(void);
/* POWERD_FAKE_EVENTS */
void sgold_charge_events(uint32_t events);
/* A call is being set up or connected: the stocks' on/off path (fact 14). */
void sgold_charge_call(bool busy);
/* The charger's events and changes, then the check when due; mv: the last battery reading, for the
   log before the first cycle. True when the published state changed. */
bool sgold_charge_poll(uint32_t now, int mv);
/* Until the next check; UINT32_MAX without a supply. */
uint32_t sgold_charge_wait_ms(uint32_t now);
/* With a supply in, the last AMC cycle's L (the stock's GetAkku(0, 6)) for the gauge. */
bool sgold_charge_low(int *mv);
/* The charging state, path and duty for the level shown (D121). */
struct display_in;
/* What the charge lifts the battery's voltage by. */
int sgold_charge_lift_mv(void);
void sgold_charge_display(struct display_in *in);
/* The charger, the state, the reason and whether the supply charges. */
void sgold_charge_status(struct powerd_battery *b);
