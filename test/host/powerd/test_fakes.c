/* SPDX-License-Identifier: MIT */
/* services/powerd/src/fakes.c: the values a test can fake, and powerd-test.cfg. */
#undef NDEBUG
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <unistd.h>

#include <platform/paths.h>
#include <powerd/powerd.h>

#include "fakes.h"

#define CFG FW89_VAR "/powerd-test.cfg"

static int charge_fake = -1, temperature_ret;

void power_charger_fake(int state) {
	charge_fake = state;
}

enum power_charger power_charger(void) {
	return POWER_CHARGER_USB;
}

int power_temperature_read(struct power_temperature *t) {
	if (temperature_ret < 0)
		return temperature_ret;
	t->dk = 2980;
	return 0;
}

static bool cfg(struct fakes *f, const char *text) {
	FILE *file = fopen(CFG, "w");
	assert(file && fputs(text, file) >= 0 && fclose(file) == 0);
	*f = (struct fakes){0};
	charge_fake = -1;
	return fakes_cfg(f);
}

int main(void) {
	struct fakes f = {0};
	int dk;

	assert(!fakes_on(&f) && fakes_charger(&f) == POWER_CHARGER_USB);
	assert(fakes_temperature(&f, &dk) && dk == 2980);
	temperature_ret = -EIO;
	assert(!fakes_temperature(&f, &dk));

	assert(fakes_set(&f, POWERD_FAKE_MV, 1999) == -ERANGE);
	assert(fakes_set(&f, POWERD_FAKE_MV, 5001) == -ERANGE && !fakes_on(&f));
	assert(fakes_set(&f, POWERD_FAKE_MV, 3700) == 0 && f.mv == 3700 && fakes_on(&f));
	assert(fakes_set(&f, POWERD_FAKE_MV, 0) == 0 && !fakes_on(&f));
	assert(fakes_set(&f, POWERD_FAKE_CHARGER, 4) == -ERANGE && charge_fake == -1);
	assert(fakes_set(&f, POWERD_FAKE_CHARGER, POWER_CHARGER_CHARGER) == 0);
	assert(charge_fake == POWER_CHARGER_CHARGER && fakes_charger(&f) == POWER_CHARGER_CHARGER);
	assert(fakes_set(&f, POWERD_FAKE_CHARGER, 0) == 0 && charge_fake == 0);
	assert(fakes_charger(&f) == POWER_CHARGER_USB);
	assert(fakes_set(&f, POWERD_FAKE_TEMP, 3200) == 0 && fakes_temperature(&f, &dk) && dk == 3200);
	assert(fakes_set(&f, POWERD_FAKE_TEMP, -1) == 0 && !fakes_temperature(&f, &dk));
	assert(fakes_set(&f, POWERD_FAKE_TEMP, 4001) == -ERANGE);
	assert(fakes_set(&f, 99, 0) == -ENOENT);

	unlink(CFG);
	f = (struct fakes){0};
	assert(!fakes_cfg(&f) && !fakes_on(&f));
	assert(cfg(&f, "# a start by the charger\r\nstart=charger\r\nmv=3650\r\n"));
	assert(f.charger == POWER_CHARGER_CHARGER && f.mv == 3650);
	assert(charge_fake == POWER_CHARGER_CHARGER);
	assert(cfg(&f, "start=charger-removed\n") && f.charger == POWER_CHARGER_NONE);
	assert(!cfg(&f, "charger=usb\nnonsense\n") && f.charger == POWER_CHARGER_USB);
	unlink(CFG);
	puts("PASS");
	return 0;
}
