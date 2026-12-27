/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <platform/paths.h>
#include <powerd/powerd.h>

#include "fakes.h"

#define TEST_CFG FW89_VAR "/powerd-test.cfg"

bool fakes_temperature(const struct fakes *f, int *dk) {
	if (f->temp) {
		*dk = f->temp;
		return f->temp > 0;
	}
	struct power_temperature t = {0};
	int ret = power_temperature_read(&t);
	*dk = t.dk;
	return ret == 0;
}

int fakes_set(struct fakes *f, int id, int32_t value) {
	switch (id) {
		case POWERD_FAKE_MV:
			if (value != 0 && (value < 2000 || value > 5000))
				return -ERANGE;
			f->mv = value;
			return 0;
		case POWERD_FAKE_CHARGER:
			if (value < 0 || value > POWER_CHARGER_NONE)
				return -ERANGE;
			f->charger = value;
			power_charger_fake(value);
			return 0;
		case POWERD_FAKE_TEMP:
			if (value < -1 || value > 4000)
				return -ERANGE;
			f->temp = value;
			return 0;
	}
	return -ENOENT;
}

bool fakes_cfg(struct fakes *f) {
	FILE *file = fopen(TEST_CFG, "r");
	char line[64];
	bool charger_start = false;

	if (!file)
		return false;
	while (fgets(line, sizeof(line), file)) {
		line[strcspn(line, "\r\n")] = '\0';
		if (!strcmp(line, "start=charger")) {
			charger_start = true;
			f->charger = POWER_CHARGER_CHARGER;
		} else if (!strcmp(line, "start=charger-removed")) {
			/* A latched charger start with no charger when powerd starts. */
			charger_start = true;
			f->charger = POWER_CHARGER_NONE;
		} else if (!strncmp(line, "mv=", 3)) {
			f->mv = atoi(line + 3);
		} else if (!strcmp(line, "charger=charger")) {
			f->charger = POWER_CHARGER_CHARGER;
		} else if (!strcmp(line, "charger=usb")) {
			f->charger = POWER_CHARGER_USB;
		} else if (line[0] && line[0] != '#') {
			printf("powerd: %s: bad line %s\n", TEST_CFG, line);
		}
	}
	fclose(file);
	if (f->charger)
		power_charger_fake(f->charger);
	return charger_start;
}
