/* SPDX-License-Identifier: MIT */
/*
 * fw89 power-info: PMIC identity, last switch-off, battery, board temperature, charger, RTC.
 * fw89 power audit: the PMIC's power registers, the power pins, the backlight, the CPU's
 *            levels, powerd's status and five battery readings, all read only (doc/powerd.md).
 * fw89 poweroff: sync, then platform/power's switch-off.
 * fw89 crash-beep: the sound a panic makes, without the panic (doc/hw/pmic.md "Crash sound").
 * fw89 restart: sync, then platform/power's restart (a RAM boot comes back in the stock firmware).
 * fw89 dmesg: the system log's RAM ring as text, oldest line first.
 * fw89 time [set SECONDS]: CLOCK_REALTIME and the RTC; set goes through ui_clock_set().
 * fw89 wdt-hang [MS]: registers a watchdog client that never beats (the hang test).
 * fw89 hang WAY: hangs or crashes the phone (platform/logs.h PLATFORM_HANG_TESTS; the report's test).
 * fw89 wdt [reset]: each watchdog client's longest gap between heartbeats (D127); reset clears
 *   them.
 * fw89 powerd status | fake-mv MV|off | fake-charger none|charger|usb|off
 *            | fake-temp DK|fail|off | fake-events BITS
 *            | set brightness|backlight|autolock N | load | charge-log: powerd's state, faked
 *            battery readings and charger (powerd/powerd.h), its settings, the CPU load
 *            (/proc/cpuload, application builds) and the charging log (the .old file first).
 *
 * Serial lines, matched by test/emu/power_test.py:
 *   power-info: pmic id=0x<id> known=<0|1> turnoff=0x<code> <name> irq=0x<s1>,0x<s2>
 *               now=0x<code> (TURNOFF_REASON read again: whether reading or running changes it)
 *   power-info: battery mv=<mv> nominal=<mv> normal=0x<raw> inverted=0x<raw> calibrated=<0|1>
 *   power-info: calibration found=<0|1> version=<v> gain=<g> offset=<o>
 *   power-info: temperature dk=<0.1 K> c=<C> code=<n> normal=0x<raw> inverted=0x<raw>
 *               status=<ok|no EELITE 67 type 3|no NTC table> ntc=0x<table address, 0 if none>
 *   power-info: charger=<unknown|absent|present> state=<none|charger|usb> start=<reason>
 *   power-info: rtc state=<ok|not-set|reset|none> seconds=<unix>
 *   crash-beep: <0|-errno>
 *   time: now=<unix> rtc=<unix> state=<...>
 *   time: set <unix> <0|-errno>
 *   wdt-hang: registered <id> timeout=<ms>
 *   hang: <way> <0|-errno>
 *   wdt: <name> longest <ms> of <timeout ms> ... wdt: done | wdt: reset
 *   power-audit: pmic id=0x<id>
 *   power-audit: reg 0x<reg> <NAME>=0x<value> | reg 0x<reg> <NAME> FAIL <err>
 *   power-audit: pin <n> <NAME> config=0x<register> level=<0|1>
 *   power-audit: backlight level=<n> of <max>, dsp pcm=<0|1>
 *   power-audit: battery mv=<mv> nominal=<mv> normal=0x<raw> inverted=0x<raw>   (five times)
 *               with cpu-info's lines and powerd's status line in between
 *   powerd: status mode=<normal|charge> start=<reason> mv=<mV> raw=<mV> percent=<n>
 *           capacity=<n> charger=<..> alert=<..> screen=<on|dim|off> level=<n>
 *           brightness=<n> backlight=<s> autolock=<s> inhibit=<0|1> offset=<mV> load=<0|1>
 *           charge=<none|wait|active|full|fault|inhibited> reason=<ok|..>
 *   powerd: <command> <0|-errno>
 *   powerd: load <text of /proc/cpuload>
 *   powerd: charge-log <line>   (each line of both files), then powerd: charge-log <lines>
 */
#include <assert.h>
#include <errno.h>
#include <sched.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <syslog.h>
#include <time.h>
#include <unistd.h>

#include <bus/bus.h>
#include <platform/cpu.h>
#include <platform/display.h>
#include <platform/dsp.h>
#include <platform/logs.h>
#include <platform/pmic.h>
#include <platform/power.h>
#include <platform/rtc.h>
#include <platform/watchdog.h>
#include <powerd/powerd.h>
#include <ui/ui.h>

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

/* What the phone's deep sleep did since the start: one line that settles whether it works on a phone. */
static void sleep_info(void) {
#ifdef CPU_SCCU_SLEEP
	static const char *const stops[] = {"no", "woke late", "last run hung", "no routine", "hung again"};
	struct cpu_sleep_stats s;
	struct timespec up;

	cpu_sleep_stats(&s);
	clock_gettime(CLOCK_MONOTONIC, &up);
	printf("power-info: sleep order=%s sleeps=%lu early=%lu frames=%lu longest=%lu slept=%lu ms of %lu "
	       "failed=%lu late=%lu worst=%lu us stopped=%s\n",
	        cpu_sleep_order(), (unsigned long)s.sleeps, (unsigned long)s.early, (unsigned long)s.frames,
	        (unsigned long)s.longest, (unsigned long)(s.slept_us / 1000u),
	        (unsigned long)(up.tv_sec * 1000 + up.tv_nsec / 1000000),
	        (unsigned long)s.abandoned, (unsigned long)s.late, (unsigned long)s.worst_awake_us,
	        s.stop < sizeof(stops) / sizeof(stops[0]) ? stops[s.stop] : "?");
	printf("power-info: awake for");
	for (unsigned int i = 0; i < CPU_SLEEP_BUSY_COUNT; i++)
		printf(" %s=%lu", cpu_sleep_busy_name((enum cpu_sleep_busy)i), (unsigned long)s.short_busy[i]);
	printf(" os=%lu wdt=%lu uart=%lu bt=%lu dma=%lu missed=%lu veto=%x\n", (unsigned long)s.short_os,
	        (unsigned long)s.short_wdt, (unsigned long)s.short_uart, (unsigned long)s.short_bt,
	        (unsigned long)s.dma, (unsigned long)s.missed, s.vetoes);
	static const char *const whys[CPU_AWAKE_COUNT - CPU_SLEEP_BUSY_COUNT] = {
	        "radio", "client", "os", "wdt", "uart", "bt", "usb", "cable", "other"};
	printf("power-info: idle awake ms");
	for (unsigned int i = 0; i < CPU_AWAKE_COUNT; i++)
		printf(" %s=%lu", i < CPU_SLEEP_BUSY_COUNT ? cpu_sleep_busy_name((enum cpu_sleep_busy)i) : whys[i - CPU_SLEEP_BUSY_COUNT],
		        (unsigned long)(s.awake_us[i] / 1000u));
	printf("\n");
#endif
}

int power_info_cmd(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	const struct pmic_boot *b = pmic_boot_info();
	const char *why = b->turnoff_read ? pmic_turnoff_name(pmic_turnoff_decode(b->turnoff)) : NULL;

	uint8_t now = 0xFF;

	(void)pmic_turnoff_read(&now);
	printf("power-info: pmic id=0x%02x type=%u known=%d turnoff=0x%02x %s irq=0x%02x,0x%02x "
	       "now=0x%02x\n",
	        b->id, b->type, b->known, b->turnoff, why ? why : "unknown", b->irq[0], b->irq[1], now);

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
	printf("power-info: calibration found=%d version=%u gain=%u offset=%d\n", cal.found,
	        cal.version, cal.gain, cal.offset);

	struct power_temperature t = {0};
	int tret = power_temperature_read(&t);
	int c10 = t.dk - 2730;
	if (tret == 0 || tret == -ENOENT)
		printf("power-info: temperature dk=%d c=%s%d.%d code=%d normal=0x%03x inverted=0x%03x "
		       "status=%s ntc=0x%08lx\n",
		        t.dk, c10 < 0 ? "-" : "", abs(c10) / 10, abs(c10) % 10, t.code, t.normal, t.inverted,
		        power_temperature_status_name(power_temperature_status()),
		        (unsigned long)power_ntc_address());
	else
		printf("power-info: temperature FAIL %d\n", tret);
	printf("power-info: charger=%s state=%s start=%s\n", charger_name(pmic_charger()),
	        power_charger_name(power_charger()), power_start_name(power_start_reason()));

	uint32_t seconds;
	rtc_read(&seconds);
	printf("power-info: rtc state=%s seconds=%lu\n", rtc_state_name(rtc_state()),
	        (unsigned long)seconds);
	sleep_info();
	return ret;
}

static int powerd_status_cmd(void);

/* Everything that draws current and can be read without changing it, for a paste from a phone. */
static int power_audit_cmd(void) {
	struct power_audit_reg regs[40];
	struct power_audit_pin pins[16];
	size_t n;

	printf("power-audit: pmic id=0x%02x\n", pmic_boot_info()->id);
	n = power_audit_regs(regs, sizeof(regs) / sizeof(regs[0]));
	for (size_t i = 0; i < n; i++)
		if (regs[i].value < 0)
			printf("power-audit: reg 0x%02x %s FAIL %d\n", regs[i].reg, regs[i].name,
			        regs[i].value);
		else
			printf("power-audit: reg 0x%02x %s=0x%02x\n", regs[i].reg, regs[i].name, regs[i].value);
	n = power_audit_pins(pins, sizeof(pins) / sizeof(pins[0]));
	for (size_t i = 0; i < n; i++)
		printf("power-audit: pin %u %s config=0x%08lx level=%d\n", pins[i].pin, pins[i].name,
		        (unsigned long)pins[i].config, pins[i].level);
	printf("power-audit: backlight level=%u of %u, dsp pcm=%d\n", display_backlight_get(),
	        DISPLAY_BACKLIGHT_LEVELS, dsp_pcm_running());
	fflush(stdout);
	char *cpu_argv[] = {"cpu-info", NULL};
	(void)cpu_info_cmd(1, cpu_argv);
	(void)powerd_status_cmd();
	for (int i = 0; i < 5; i++) {
		struct power_battery bat;
		int ret = power_battery_read(&bat);

		if (ret < 0)
			printf("power-audit: battery FAIL %d\n", ret);
		else
			printf("power-audit: battery mv=%d nominal=%d normal=0x%03x inverted=0x%03x\n", bat.mv,
			        bat.mv_nominal, bat.normal, bat.inverted);
		usleep(200 * 1000);
	}
	return 0;
}

int power_cmd(int argc, char *argv[]) {
	if (argc >= 2 && !strcmp(argv[1], "audit"))
		return power_audit_cmd();
	printf("usage: fw89 power audit\n");
	return -EINVAL;
}

int crash_beep_cmd(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	int ret = pmic_crash_beep();

	printf("crash-beep: %d\n", ret);
	return ret < 0 ? 1 : 0;
}

int poweroff_cmd(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	printf("poweroff: sync\n");
	fflush(stdout);
	sync();
	power_off();
}

int restart_cmd(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	printf("restart: sync\n");
	fflush(stdout);
	sync();
	power_restart();
}

int time_cmd(int argc, char *argv[]) {
	if (argc >= 3 && strcmp(argv[1], "set") == 0) {
		struct timespec ts = {.tv_sec = (time_t)strtoul(argv[2], NULL, 0)};
		int ret = ui_clock_set(&ts);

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

/* /data/fw89var/logs (D101, D113): "logs flush" writes the ring to dmesg.log now ("logs: flush
   <ret>"); "logs crash" stores to an unmapped address, a data abort: the panic, the crash report
   and the stop; "logs align" the same by an unaligned load; "logs assert" fails an assertion in a task of its own while the log is held with
   more than a batch pending, so that only the report itself wakes the writer, and ends the hold
   with "logs: assert <ret>" (application images only). */
#ifdef FW89_DIAGNOSTICS
static int asserting(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	for (int i = 0; i < 80; i++)
		syslog(LOG_INFO, "logs: line %d before the assertion, to fill a batch of 4 KiB\n", i);
	usleep(1000000);
	assert(!"logs assert");
	return 0;
}
#endif

int logs_cmd(int argc, char *argv[]) {
	const char *what = argc >= 2 ? argv[1] : "";

	if (!strcmp(what, "flush")) {
		printf("logs: flush %d\n", platform_log_flush());
		return 0;
	}
#ifdef FW89_DIAGNOSTICS
	if (!strcmp(what, "crash")) {
		printf("logs: crash\n");
		fflush(stdout);
		usleep(100000);
		*(volatile uint32_t *)0x30000000u = 0xDEAD;
		return 0;
	}
	if (!strcmp(what, "align")) {
		uint32_t words[2] = {0x11223344, 0x55667788};
		volatile uintptr_t at = (uintptr_t)words + 1;
		printf("logs: crash by an unaligned load\n");
		fflush(stdout);
		usleep(100000);
		uint32_t got;
		__asm__ volatile("ldr %0, [%1]" : "=r"(got) : "r"(at) : "memory");
		printf("logs: no crash, loaded %08lx\n", (unsigned long)got);
		return 0;
	}
	if (!strcmp(what, "assert")) {
		platform_log_quiet(true);
		int pid = task_create("asserting", 100, 4096, asserting, NULL);
		int ret = pid < 0 ? -errno : 0;
		for (int i = 0; i < 30; i++)
			usleep(100000); /* the task's SIGCHLD ends one of them early */
		platform_log_quiet(false);
		printf("logs: assert %d\n", ret);
		return 0;
	}
#endif
	printf("logs: usage: logs flush|crash|align|assert\n");
	return -EINVAL;
}

static void dmesg_emit(const char *text, size_t n, void *ctx) {
	(void)ctx;
	fwrite(text, 1, n, stdout);
}

/* fw89 dmesg: the system log's RAM ring, oldest line first (also while /data is not mounted). */
int dmesg_cmd(int argc, char *argv[]) {
	(void)argc;
	(void)argv;
	int ret = platform_log_text(dmesg_emit, NULL);
	fflush(stdout);
	if (ret < 0)
		printf("dmesg: failed %d\n", ret);
	return ret < 0 ? ret : 0;
}

/* "wdt-hang event": an idle client whose input waits and is never taken. "wdt-hang ping": an
   idle client that never answers the watchdog's ping. */
static bool hang_pending(void *ctx) {
	return *(const bool *)ctx;
}

static void hang_ping(void *ctx) {
	(void)ctx;
}

int wdt_hang_cmd(int argc, char *argv[]) {
	static bool input;
	static const struct watchdog_source event = {hang_pending, NULL, &input};
	static const struct watchdog_source ping = {NULL, hang_ping, NULL};
	bool idle = argc >= 2 && (!strcmp(argv[1], "event") || !strcmp(argv[1], "ping"));
	uint32_t ms = argc >= 2 && !idle ? (uint32_t)strtoul(argv[1], NULL, 0) : 1000u;

	if (ms < WATCHDOG_CHECK_MS)
		ms = WATCHDOG_CHECK_MS;

	int id = watchdog_register("wdt-hang", ms);
	if (id >= 0 && idle) {
		input = argv[1][0] == 'e';
		watchdog_source(id, input ? &event : &ping);
		watchdog_idle(id);
	}
	printf("wdt-hang: registered %d timeout=%lu%s%s\n", id, (unsigned long)ms, idle ? " " : "",
	        idle ? argv[1] : "");
	return id < 0 ? id : 0;
}

int hang_cmd(int argc, char *argv[]) {
	int ret = argc >= 2 ? platform_hang_test(argv[1]) : -EINVAL;

	printf("hang: %s %d\n", argc >= 2 ? argv[1] : PLATFORM_HANG_TESTS, ret);
	return ret;
}

int wdt_cmd(int argc, char *argv[]) {
	if (argc >= 2 && !strcmp(argv[1], "reset")) {
		watchdog_reset_longest();
		printf("wdt: reset\n");
		return 0;
	}
	const char *name;
	uint32_t timeout, longest;
	for (int i = 0; i < WATCHDOG_MAX_CLIENTS; i++)
		if (watchdog_client(i, &name, &timeout, &longest))
			printf("wdt: %s longest %lu of %lu\n", name, (unsigned long)longest,
			        (unsigned long)timeout);
	printf("wdt: done\n");
	return 0;
}

static int powerd_call(uint16_t type, int32_t id, int32_t value, struct bus_msg *reply) {
	struct bus *b = bus_open(BUS_EP_TEST1, 0); /* TEST2 stays open after `fw89 audio` */
	if (!b)
		return -errno;
	struct powerd_req req = {.id = id, .value = value};
	int ret = bus_call(b, BUS_EP_POWERD, type, &req, sizeof(req), reply, 3000);
	bus_close(b);
	return ret < 0 ? ret : reply->h.status;
}

static const char *const screen_names[] = {"on", "dim", "off"};
static const char *const alert_names[] = {"none", "low", "empty"};
static const char *const charge_names[] = {"none", "wait", "active", "full", "fault", "inhibited"};
static const char *const reason_names[] = {"ok", "pmic-overvoltage", "overvoltage", "short",
        "unexpected", "timeout", "temperature", "no-temperature", "no-voltage", "unsupported",
        "refused"};

static int powerd_status_cmd(void) {
	struct bus_msg reply;
	int ret = powerd_call(POWERD_REQ_STATUS, 0, 0, &reply);
	if (ret < 0) {
		printf("powerd: status %d\n", ret);
		return ret;
	}
	struct powerd_status s;
	memcpy(&s, reply.data, sizeof(s));
	printf("powerd: status mode=%s start=%s mv=%u raw=%u percent=%u capacity=%u charger=%s "
	       "alert=%s screen=%s level=%u brightness=%u backlight=%u autolock=%u inhibit=%u "
	       "offset=%d load=%u charge=%s reason=%s\n",
	        s.mode == POWERD_MODE_CHARGE  ? "charge"
	        : s.mode == POWERD_MODE_ALARM ? "alarm"
	                                      : "normal",
	        power_start_name((enum power_start)s.start), s.battery.mv, s.battery.raw_mv,
	        s.battery.percent, s.battery.capacity,
	        power_charger_name((enum power_charger)s.battery.charger),
	        s.battery.alert < 3 ? alert_names[s.battery.alert] : "?",
	        s.screen.state < 3 ? screen_names[s.screen.state] : "?", s.screen.level, s.brightness,
	        s.backlight_s, s.autolock_s, s.inhibit, s.battery.offset_mv, s.battery.loaded,
	        s.battery.charge < 6 ? charge_names[s.battery.charge] : "?",
	        s.battery.charge_reason < sizeof(reason_names) / sizeof(reason_names[0])
	                ? reason_names[s.battery.charge_reason]
	                : "?");
	return 0;
}

static int cpuload(void) {
	char text[96];
	FILE *f = fopen("/proc/cpuload", "r");
	if (!f) {
		printf("powerd: load %d\n", -errno);
		return -errno;
	}
	size_t n = fread(text, 1, sizeof(text) - 1, f);
	fclose(f);
	text[n] = '\0';
	text[strcspn(text, "\r\n")] = '\0';
	printf("powerd: load %s\n", text);
	return 0;
}

static int charge_log_cmd(void) {
	static const char *const files[] = {POWERD_CHARGE_LOG_OLD, POWERD_CHARGE_LOG};
	char line[160];
	int lines = 0;

	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		FILE *f = fopen(files[i], "r");
		if (!f)
			continue;
		while (fgets(line, sizeof(line), f)) {
			line[strcspn(line, "\r\n")] = '\0';
			printf("powerd: charge-log %s\n", line);
			lines++;
		}
		fclose(f);
	}
	printf("powerd: charge-log %d\n", lines);
	return 0;
}

int powerd_cmd(int argc, char *argv[]) {
	struct bus_msg reply;
	int ret = -EINVAL;
	const char *what = argc >= 2 ? argv[1] : "";

	if (!strcmp(what, "status"))
		return powerd_status_cmd();
	if (!strcmp(what, "load"))
		return cpuload();
	if (!strcmp(what, "charge-log"))
		return charge_log_cmd();
	if (!strcmp(what, "vibrate") && argc == 4) {
		char *end;
		/* A strength, or a pattern's number + 512 (POWERD_VIBRATE_PATTERN). */
		long strength = strtol(argv[2], &end, 0);
		if (!*argv[2] || *end || strength < 0 || strength > 1023)
			return -EINVAL;
		long ms = strtol(argv[3], &end, 10);
		if (*argv[3] && !*end && ms >= 0 && ms <= INT32_MAX)
			ret = powerd_call(POWERD_REQ_VIBRATE, strength, ms, &reply);
	} else if (!strcmp(what, "fake-mv") && argc >= 3) {
		int32_t mv = strcmp(argv[2], "off") ? (int32_t)strtol(argv[2], NULL, 0) : 0;
		ret = powerd_call(POWERD_REQ_FAKE, POWERD_FAKE_MV, mv, &reply);
	} else if (!strcmp(what, "fake-charger") && argc >= 3) {
		static const char *const names[] = {"off", "charger", "usb", "none"};
		int32_t v = -1;
		for (int i = 0; i < 4; i++)
			if (!strcmp(argv[2], names[i]))
				v = i;
		if (v >= 0)
			ret = powerd_call(POWERD_REQ_FAKE, POWERD_FAKE_CHARGER, v, &reply);
	} else if (!strcmp(what, "fake-temp") && argc >= 3) {
		int32_t dk = !strcmp(argv[2], "off")    ? 0
		             : !strcmp(argv[2], "fail") ? -1
		                                        : (int32_t)strtol(argv[2], NULL, 0);
		ret = powerd_call(POWERD_REQ_FAKE, POWERD_FAKE_TEMP, dk, &reply);
	} else if (!strcmp(what, "fake-events") && argc >= 3) {
		ret = powerd_call(
		        POWERD_REQ_FAKE, POWERD_FAKE_EVENTS, (int32_t)strtol(argv[2], NULL, 0), &reply);
	} else if (!strcmp(what, "set") && argc >= 4) {
		static const char *const names[] = {"", "brightness", "backlight", "autolock", "erase-suspend"};
		for (int i = 1; i < 5; i++)
			if (!strcmp(argv[2], names[i]))
				ret = powerd_call(POWERD_REQ_SET, i, (int32_t)strtol(argv[3], NULL, 0), &reply);
	} else {
		printf("powerd: usage: fw89 powerd status | vibrate STRENGTH MS | fake-mv MV|off | "
		       "fake-charger none|charger|usb|off | fake-temp DK|fail|off | fake-events BITS | "
		       "set brightness|backlight|autolock|erase-suspend N | load | "
		       "charge-log\n");
		return -EINVAL;
	}
	printf("powerd: %s %d\n", what, ret);
	return ret;
}
