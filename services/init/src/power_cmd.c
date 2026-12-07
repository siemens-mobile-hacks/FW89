/* SPDX-License-Identifier: MIT */
/*
 * fw89 power-info: PMIC identity, last switch-off, battery, charger, RTC.
 * fw89 poweroff: sync, then platform/power's switch-off.
 * fw89 time [set SECONDS]: CLOCK_REALTIME and the RTC; set goes through clock_settime().
 * fw89 wdt-hang [MS]: registers a watchdog client that never beats (the hang test).
 *
 * Serial lines, matched by test/emu/power_test.py:
 *   power-info: pmic id=0x<id> known=<0|1> turnoff=0x<code> <name> irq=0x<s1>,0x<s2>
 *               now=0x<code> (TURNOFF_REASON read again: whether reading or running changes it)
 *   power-info: battery mv=<mv> nominal=<mv> normal=0x<raw> inverted=0x<raw> calibrated=<0|1>
 *   power-info: calibration found=<0|1> version=<v> gain=<g> offset=<o>
 *   power-info: charger=<unknown|absent|present> state=<none|charger|usb> start=<reason>
 *   power-info: rtc state=<ok|not-set|reset|none> seconds=<unix>
 *   time: now=<unix> rtc=<unix> state=<...>
 *   time: set <unix> <0|-errno>
 *   wdt-hang: registered <id> timeout=<ms>
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <platform/pmic.h>
#include <platform/power.h>
#include <platform/rtc.h>
#include <platform/watchdog.h>

#include "debug_cmd.h"

static const char *charger_name(enum pmic_charger c) {
	switch (c) {
		case PMIC_CHARGER_ABSENT:
			return "absent";
		case PMIC_CHARGER_PRESENT:
			return "present";
		default:
			return "unknown";
	}
}

int power_info_cmd(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	const struct pmic_boot *b = pmic_boot_info();
	const char *why = b->turnoff_read ? pmic_turnoff_name(pmic_turnoff_decode(b->turnoff)) : NULL;

	uint8_t now = 0xFF;

	(void)pmic_turnoff_read(&now);
	printf("power-info: pmic id=0x%02x known=%d turnoff=0x%02x %s irq=0x%02x,0x%02x now=0x%02x\n",
	        b->id, b->known, b->turnoff, why ? why : "unknown", b->irq[0], b->irq[1], now);

	struct power_battery bat;
	int ret = power_battery_read(&bat);
	if (ret == 0)
		printf("power-info: battery mv=%d nominal=%d normal=0x%03x inverted=0x%03x "
		       "calibrated=%d\n",
		        bat.mv, bat.mv_nominal, bat.normal, bat.inverted, bat.calibrated);
	else
		printf("power-info: battery FAIL %d\n", ret);

	struct power_calibration cal;
	power_calibration_get(&cal);
	printf("power-info: calibration found=%d version=%u gain=%u offset=%u\n", cal.found,
	        cal.version, cal.gain, cal.offset);
	printf("power-info: charger=%s state=%s start=%s\n", charger_name(pmic_charger()),
	        power_charger_name(power_charger()), power_start_name(power_start_reason()));

	uint32_t seconds;
	rtc_read(&seconds);
	printf("power-info: rtc state=%s seconds=%lu\n", rtc_state_name(rtc_state()),
	        (unsigned long)seconds);
	return ret;
}

int poweroff_cmd(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	printf("poweroff: sync\n");
	fflush(stdout);
	sync();
	power_off();
}

int time_cmd(int argc, char *argv[]) {
	if (argc >= 3 && strcmp(argv[1], "set") == 0) {
		struct timespec ts = {.tv_sec = (time_t)strtoul(argv[2], NULL, 0)};
		int ret = clock_settime(CLOCK_REALTIME, &ts) == 0 ? 0 : -errno;

		printf("time: set %lu %d\n", (unsigned long)ts.tv_sec, ret);
		return ret;
	}

	struct timespec now;
	uint32_t rtc;
	clock_gettime(CLOCK_REALTIME, &now);
	rtc_read(&rtc);
	printf("time: now=%lu rtc=%lu state=%s\n", (unsigned long)now.tv_sec, (unsigned long)rtc,
	        rtc_state_name(rtc_state()));
	return 0;
}

int wdt_hang_cmd(int argc, char *argv[]) {
	uint32_t ms = argc >= 2 ? (uint32_t)strtoul(argv[1], NULL, 0) : 1000u;

	if (ms < WATCHDOG_CHECK_MS)
		ms = WATCHDOG_CHECK_MS;

	int id = watchdog_register("wdt-hang", ms);
	printf("wdt-hang: registered %d timeout=%lu\n", id, (unsigned long)ms);
	return id < 0 ? id : 0;
}
