/* SPDX-License-Identifier: MIT */
/* The tests' battery, charger and temperature (debug builds; elsewhere all of it stays off):
   POWERD_REQ_FAKE and, for the start modes, FW89_VAR "/powerd-test.cfg". */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <platform/power.h>

struct fakes {
	int mv;      /* 0: off */
	int charger; /* 0: off, else enum power_charger */
	int temp;    /* 0: off, -1: a failed reading, else 0.1 K */
};

static inline bool fakes_on(const struct fakes *f) {
	return f->mv || f->charger || f->temp;
}

static inline enum power_charger fakes_charger(const struct fakes *f) {
	return f->charger ? (enum power_charger)f->charger : power_charger();
}

/* power_temperature_read()'s value and success, or the fake's. */
bool fakes_temperature(const struct fakes *f, int *dk);
/* POWERD_FAKE_MV, _CHARGER and _TEMP: 0, -ERANGE, or -ENOENT for another id. */
int fakes_set(struct fakes *f, int id, int32_t value);
/* Reads the file: start=charger, start=charger-removed, mv=N, charger=charger|usb. True when the
   charger is to have started the phone. */
bool fakes_cfg(struct fakes *f);
