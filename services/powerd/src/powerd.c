/* SPDX-License-Identifier: MIT */
/*
 * powerd on the phone (powerd/powerd.h): one thread reads the battery, follows the charger,
 * runs the policy (core.h) and answers the bus. It owns the backlight; the UI tells it about keys
 * and shows its alerts.
 */
#include <errno.h>
#include <bluetooth/service.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include <audiod/audiod.h>
#include <platform/cpu.h>
#include <platform/display.h>
#include <platform/dsp.h>
#include <platform/power.h>
#include <platform/watchdog.h>
#include <settings/settings.h>

#include "core.h"

#define STACK_SIZE     16384 /* settings writes and sync reach sieffs, 7.7 KB seen on a phone */
#define SAMPLE_MS      2000u  /* battery readings */
#define PUBLISH_MS     60000u /* the battery state at least this often */
#define LOOP_MS        500u   /* the charger queue and the watchdog */
#define WDT_TIMEOUT_MS 10000u
#define STOP_TIMEOUT   1000 /* audiod's stop at switch-off */
#define SHUTDOWN_UI_MS 1000 /* the UI's shutdown screen, when powerd switches off by itself */
#define DSP_RETRY_MS   5000u  /* screen off: the next try to idle a DSP that is awake */
#define TEST_CFG       "/data/powerd-test.cfg"
#define CHARGE_LOG_MAX 65536L
#define CHARGE_LOG_MS  60000u

static const struct settings_key keys[] = {
        SETTINGS_KEY_INT(POWERD_SET_BRIGHTNESS, "brightness", DISPLAY_BACKLIGHT_DEFAULT, 1,
                DISPLAY_BACKLIGHT_LEVELS),
        SETTINGS_KEY_INT(POWERD_SET_BACKLIGHT_S, "backlight_s", 30, 5, 600),
        SETTINGS_KEY_INT(POWERD_SET_AUTOLOCK_S, "autolock_s", 0, 0, 3600),
};

static const struct settings_ns power_ns = {
        .name = "power",
        .id = SETTINGS_NS_POWER,
        .version = 1,
        .keys = keys,
        .n_keys = sizeof(keys) / sizeof(keys[0]),
};

static struct {
	pthread_mutex_t lock; /* the state below, for powerd_wait_normal() and the status */
	pthread_cond_t mode_cv;
	struct bus *bus;
	struct settings *set;
	struct gauge gauge;
	struct policy pol;
	struct powerd_battery bat;
	uint8_t mode;
	uint8_t start;
	enum power_charger charger;
	int fake_mv;      /* 0: off */
	int fake_charger; /* 0: off, else enum power_charger */
	bool playing;
	bool dsp_busy_said; /* "dsp busy" once per screen-off, not at every retry */
	uint32_t dsp_next;
	uint32_t next_sample, last_publish;
	int wdt;
	uint32_t next_log;
	struct cpu_snapshot log_cpu;
	bool log_cpu_valid, log_failed;
} P = {.lock = PTHREAD_MUTEX_INITIALIZER, .mode_cv = PTHREAD_COND_INITIALIZER, .wdt = -1};

static pthread_mutex_t shutdown_lock = PTHREAD_MUTEX_INITIALIZER;

__attribute__((format(printf, 1, 2))) static void say(const char *fmt, ...) {
	char line[128];
	va_list ap;

	va_start(ap, fmt);
	int n = vsnprintf(line, sizeof(line) - 1, fmt, ap);
	va_end(ap);
	if (n < 0)
		return;
	if (n > (int)sizeof(line) - 2)
		n = (int)sizeof(line) - 2;
	line[n] = '\n';
	line[n + 1] = '\0';
	printf("powerd: %s", line);
	fflush(stdout);
	/* Sent before anything else logs (hal_log goes straight to the UART) or the CPU stops. */
	tcdrain(STDOUT_FILENO);
}

static uint32_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000);
}

static void publish(uint16_t type, const void *data, size_t len) {
	if (P.bus)
		bus_publish(P.bus, BUS_TOPIC_BATTERY, type, data, len);
}

/* --- Settings ------------------------------------------------------------------------------- */

static struct settings *settings(bool create) {
	if (!P.set && (create || access(SETTINGS_DIR "/power", F_OK) == 0))
		P.set = settings_open(&power_ns, NULL, P.bus);
	return P.set;
}

static int32_t setting(int id) {
	if (settings(false))
		return settings_get_int(P.set, (uint16_t)id);
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
		if (keys[i].id == id)
			return keys[i].def;
	return 0;
}

static void read_cfg(struct policy_cfg *cfg) {
	cfg->brightness = (uint8_t)setting(POWERD_SET_BRIGHTNESS);
	cfg->backlight_ms = (uint32_t)setting(POWERD_SET_BACKLIGHT_S) * 1000u;
	cfg->autolock_ms = (uint32_t)setting(POWERD_SET_AUTOLOCK_S) * 1000u;
}

/* --- Battery -------------------------------------------------------------------------------- */

static enum power_charger charger_now(void) {
	return P.fake_charger ? (enum power_charger)P.fake_charger : power_charger();
}

static bool charging(void) {
	return charger_now() != POWER_CHARGER_NONE;
}

static int read_mv(int *raw) {
	struct power_battery b;
	if (P.fake_mv) {
		*raw = P.fake_mv;
		return 0;
	}
	int ret = power_battery_read(&b);
	if (ret == 0)
		*raw = b.mv;
	return ret;
}

static void apply(uint32_t act, uint32_t now);

static void publish_battery(bool changed) {
	if (changed)
		say("battery mv=%u raw=%u offset=%d load=%u capacity=%u percent=%u charger=%s alert=%s%s",
		        P.bat.mv, P.bat.raw_mv, P.bat.offset_mv, P.bat.loaded, P.bat.capacity,
		        P.bat.percent, power_charger_name(P.bat.charger), policy_alert_name(P.bat.alert),
		        P.bat.fake ? " fake" : "");
	publish(POWERD_EVT_BATTERY, &P.bat, sizeof(P.bat));
	P.last_publish = now_ms();
}

static void sample(uint32_t now) {
	int raw = 0;

	P.next_sample = now + SAMPLE_MS;
	if (read_mv(&raw) < 0)
		raw = -1;
	struct powerd_battery b = P.bat;
	bool loaded = P.pol.screen != POWERD_SCREEN_OFF || P.playing;
	uint32_t act = policy_sample(&P.pol, &P.gauge, &b, raw, P.charger, loaded, now);
	b.fake = P.fake_mv || P.fake_charger;

	pthread_mutex_lock(&P.lock);
	bool changed = b.percent != P.bat.percent || b.charging != P.bat.charging ||
	               b.charger != P.bat.charger || b.alert != P.bat.alert || b.fake != P.bat.fake;
	P.bat = b;
	pthread_mutex_unlock(&P.lock);
	if (changed || (raw >= 0 && now - P.last_publish >= PUBLISH_MS))
		publish_battery(changed);
	apply(act, now);
}

/* A faked value or the charger changed: start the gauge again from the next reading. */
static void resample(uint32_t now) {
	gauge_reset(&P.gauge);
	sample(now);
}

/* --- The charging log (doc/powerd.md, "Charging log") ---------------------------------------- */

__attribute__((format(printf, 1, 2))) static void charge_log(const char *fmt, ...) {
	struct stat st;

	if (stat(POWERD_CHARGE_LOG, &st) == 0 && st.st_size >= CHARGE_LOG_MAX) {
		unlink(POWERD_CHARGE_LOG_OLD);
		rename(POWERD_CHARGE_LOG, POWERD_CHARGE_LOG_OLD);
	}
	FILE *f = fopen(POWERD_CHARGE_LOG, "a");
	if (!f) {
		if (!P.log_failed)
			say("charge log failed %d", -errno);
		P.log_failed = true;
		return;
	}
	P.log_failed = false;
	struct timespec ts;
	struct tm tm;
	time_t t = time(NULL);
	char stamp[24] = "-";
	clock_gettime(CLOCK_MONOTONIC, &ts);
	if (gmtime_r(&t, &tm))
		strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &tm);
	fprintf(f, "%s up=%lu ", stamp, (unsigned long)ts.tv_sec);
	va_list ap;
	va_start(ap, fmt);
	vfprintf(f, fmt, ap);
	va_end(ap);
	fputc('\n', f);
	fclose(f);
}

static const char *mode_name(int mode) {
	return mode == POWERD_MODE_CHARGE ? "charge" : mode < 0 ? "off" : "normal";
}

/* Once a minute while a charger is in: what the battery does and what the phone draws. */
static void charge_log_tick(uint32_t now) {
	if (charger_now() == POWER_CHARGER_NONE || (int32_t)(now - P.next_log) < 0)
		return;
	P.next_log = now + CHARGE_LOG_MS;

	struct cpu_snapshot s;
	struct cpu_load load;
	char cpu[24] = "-";
	cpu_stats_snapshot(&s);
	if (P.log_cpu_valid && cpu_load(&P.log_cpu, &s, &load))
		snprintf(cpu, sizeof(cpu), "%u%%@%luMHz", load.pct, (unsigned long)(load.khz / 1000u));
	P.log_cpu = s;
	P.log_cpu_valid = true;
	charge_log("mode=%s charger=%s mv=%u raw=%u percent=%u screen=%s playing=%u cpu=%s%s",
	        mode_name(P.mode), power_charger_name(P.bat.charger), P.bat.mv, P.bat.raw_mv,
	        P.bat.percent, policy_screen_name(P.pol.screen), P.playing, cpu,
	        P.bat.fake ? " fake" : "");
}

/* --- Screen, DSP, alerts -------------------------------------------------------------------- */

/*
 * With the screen off the DSP is idled whenever it is awake and audiod isn't playing: at the
 * screen's off, then every DSP_RETRY_MS. That covers playback, a beep, layer 1 or a call that
 * ends after the screen went off, and anything that woke the DSP meanwhile.
 */
static void dsp_idle(uint32_t now) {
	struct dsp_info info;

	if (P.playing || P.pol.screen != POWERD_SCREEN_OFF || (int32_t)(now - P.dsp_next) < 0)
		return;
	P.dsp_next = now + DSP_RETRY_MS;
	dsp_get_info(&info);
	if (info.state < 0 || info.powered_down)
		return; /* not booted (charge-only mode, a refused stream), or idle already */
	int ret = dsp_power_down();
	if (ret == -EBUSY && P.dsp_busy_said)
		return;
	P.dsp_busy_said = ret == -EBUSY;
	say("dsp %s %d", ret == 0 ? "gated" : ret == -EBUSY ? "busy" : "error", ret);
}

static void backlight(bool fresh, uint32_t now) {
	unsigned int level = policy_level(&P.pol);
	int ret = display_backlight_set(level);

	if (policy_backlight_result(&P.pol, ret, fresh, now))
		say("backlight level=%u error %d%s", level, ret, P.pol.bl_retry ? ", again" : "");
}

static void apply(uint32_t act, uint32_t now) {
	if (act & POLICY_ACT_SCREEN) {
		struct powerd_screen s = {.state = P.pol.screen, .level = (uint8_t)policy_level(&P.pol)};
		backlight(true, now);
		say("screen %s level=%u", policy_screen_name(s.state), s.level);
		publish(POWERD_EVT_SCREEN, &s, sizeof(s));
		if (s.state == POWERD_SCREEN_OFF) {
			P.dsp_next = now;
			P.dsp_busy_said = false;
			dsp_idle(now);
		}
	} else if (act & POLICY_ACT_BACKLIGHT) {
		backlight(false, now);
	}
	if (act & POLICY_ACT_AUTOLOCK) {
		say("autolock");
		publish(POWERD_EVT_AUTOLOCK, NULL, 0);
	}
	if (act & (POLICY_ACT_ALERT_LOW | POLICY_ACT_ALERT_EMPTY)) {
		struct powerd_alert a = {
		        .alert = act & POLICY_ACT_ALERT_EMPTY ? POWERD_ALERT_EMPTY : POWERD_ALERT_LOW,
		        .percent = P.bat.percent,
		        .seconds = POWERD_EMPTY_COUNTDOWN_S,
		};
		say("alert %s percent=%u", policy_alert_name(a.alert), a.percent);
		publish(POWERD_EVT_ALERT, &a, sizeof(a));
		apply(policy_activity(&P.pol, now), now);
	}
	if (act & POLICY_ACT_SHUTDOWN)
		powerd_shutdown("battery-empty");
}

static void set_mode(uint8_t mode) {
	pthread_mutex_lock(&P.lock);
	P.mode = mode;
	P.pol.charge_mode = mode == POWERD_MODE_CHARGE;
	pthread_cond_broadcast(&P.mode_cv);
	pthread_mutex_unlock(&P.lock);
	struct powerd_mode m = {.mode = mode};
	publish(POWERD_EVT_MODE, &m, sizeof(m));
}

static void charger_changed(uint32_t now) {
	enum power_charger c = charger_now();
	if (c == P.charger)
		return;
	P.charger = c;
	charge_log("charger %s", power_charger_name(c));
	P.next_log = now;
	resample(now);
	apply(policy_activity(&P.pol, now), now);
	if (c == POWER_CHARGER_NONE && P.mode == POWERD_MODE_CHARGE)
		powerd_shutdown("charger-removed"); /* doc/hw/charging.md fact 26 */
}

/* --- Bus ------------------------------------------------------------------------------------ */

static void status(struct powerd_status *s) {
	pthread_mutex_lock(&P.lock);
	*s = (struct powerd_status){
	        .battery = P.bat,
	        .screen = {.state = P.pol.screen, .level = (uint8_t)policy_level(&P.pol)},
	        .mode = P.mode,
	        .start = P.start,
	        .inhibit = P.pol.inhibit,
	        .brightness = P.pol.cfg.brightness,
	        .backlight_s = (uint16_t)(P.pol.cfg.backlight_ms / 1000u),
	        .autolock_s = (uint16_t)(P.pol.cfg.autolock_ms / 1000u),
	};
	pthread_mutex_unlock(&P.lock);
}

static int set_setting(int id, int32_t value, uint32_t now) {
	const struct settings_key *k = NULL;
	for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++)
		if (keys[i].id == id)
			k = &keys[i];
	if (!k)
		return -ENOENT;
	if (value == POWERD_VALUE_DEFAULT)
		value = k->def;
	if (value < k->min || value > k->max)
		return -ERANGE;
	if (!settings(true))
		return -errno;
	int ret = settings_set_int(P.set, (uint16_t)id, value);
	if (ret < 0)
		return ret;
	struct policy_cfg cfg;
	read_cfg(&cfg);
	apply(policy_configure(&P.pol, &cfg, now), now);
	return 0;
}

static int fake(int id, int32_t value, uint32_t now) {
#ifdef FW89_DEBUG
	if (id == POWERD_FAKE_MV) {
		if (value != 0 && (value < 2000 || value > 5000))
			return -ERANGE;
		P.fake_mv = value;
		resample(now);
		return 0;
	}
	if (id == POWERD_FAKE_CHARGER) {
		if (value < 0 || value > POWER_CHARGER_NONE)
			return -ERANGE;
		P.fake_charger = value;
		charger_changed(now);
		sample(now);
		return 0;
	}
	return -ENOENT;
#else
	(void)id;
	(void)value;
	(void)now;
	return -ENOSYS;
#endif
}

static void request(const struct bus_msg *m, int len, uint32_t now) {
	struct powerd_req req = {0};
	int ret = 0;
	bool answer = m->h.kind == BUS_K_REQUEST || m->h.kind == BUS_K_CALL;

	if (len >= (int)sizeof(req))
		memcpy(&req, m->data, sizeof(req));
	switch (m->h.type) {
		case POWERD_REQ_STATUS: {
			struct powerd_status s;
			status(&s);
			if (answer)
				bus_reply(P.bus, m, 0, &s, sizeof(s));
			return;
		}
		case POWERD_REQ_POWEROFF:
			if (answer)
				bus_reply(P.bus, m, 0, NULL, 0);
			powerd_shutdown("request");
		case POWERD_REQ_RESTART:
			if (answer)
				bus_reply(P.bus, m, 0, NULL, 0);
			powerd_restart("request");
		case POWERD_REQ_ACTIVITY:
			apply(policy_activity(&P.pol, now), now);
			break;
		case POWERD_REQ_SCREEN_OFF:
			apply(policy_screen_off(&P.pol), now);
			break;
		case POWERD_REQ_GET:
			req.value = setting(req.id);
			if (answer)
				bus_reply(P.bus, m, 0, &req, sizeof(req));
			return;
		case POWERD_REQ_SET:
			ret = set_setting(req.id, req.value, now);
			break;
		case POWERD_REQ_INHIBIT:
			apply(policy_inhibit(&P.pol, req.value != 0, now), now);
			break;
		case POWERD_REQ_SWITCH_ON:
			if (P.mode == POWERD_MODE_CHARGE) {
				say("switch on");
				set_mode(POWERD_MODE_NORMAL);
				if (charging())
					charge_log("switch on");
			}
			apply(policy_activity(&P.pol, now), now);
			break;
		case POWERD_REQ_FAKE:
			ret = fake(req.id, req.value, now);
			break;
		default:
			ret = -ENOSYS;
			break;
	}
	if (answer)
		bus_reply(P.bus, m, ret, &req, sizeof(req));
}

static void message(const struct bus_msg *m, int len, uint32_t now) {
	if (m->h.kind == BUS_K_EVENT) {
		if (m->h.type == AUDIOD_EVT_STATE && len >= (int)sizeof(struct audiod_status)) {
			struct audiod_status st;
			memcpy(&st, m->data, sizeof(st));
			P.playing = st.state == AUDIOD_PLAYING;
		}
		return;
	}
	if (m->h.kind == BUS_K_SEND || m->h.kind == BUS_K_REQUEST || m->h.kind == BUS_K_CALL)
		request(m, len, now);
}

/* --- The thread ----------------------------------------------------------------------------- */

static void *thread(void *arg) {
	(void)arg;
	for (;;) {
		watchdog_beat(P.wdt);
		uint32_t now = now_ms();
		uint32_t wait = LOOP_MS, t = policy_wait_ms(&P.pol, now);
		if (t < wait)
			wait = t;
		t = (int32_t)(P.next_sample - now) > 0 ? P.next_sample - now : 0;
		if (t < wait)
			wait = t;

		struct bus_msg m;
		int len = P.bus ? bus_recv(P.bus, &m, (int)wait) : -EAGAIN;
		if (!P.bus)
			usleep(wait * 1000u);
		now = now_ms();
		if (len >= 0)
			message(&m, len, now);

		struct power_charger_event ev;
		while (power_charger_wait(&ev, 0))
			publish(POWERD_EVT_CHARGER, &ev, sizeof(ev));
		charger_changed(now);
		if ((int32_t)(now - P.next_sample) >= 0)
			sample(now);
		apply(policy_tick(&P.pol, now), now);
		charge_log_tick(now);
		dsp_idle(now);
	}
	return NULL;
}

#ifdef FW89_DEBUG
/* Debug builds: /data/powerd-test.cfg, KEY=VALUE lines: start=charger, mv=N, charger=..., for
   the start-mode tests (the emulator has no charger). */
static bool test_cfg(void) {
	FILE *f = fopen(TEST_CFG, "r");
	char line[64];
	bool charger_start = false;

	if (!f)
		return false;
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = '\0';
		if (!strcmp(line, "start=charger")) {
			charger_start = true;
			P.fake_charger = POWER_CHARGER_CHARGER;
		} else if (!strncmp(line, "mv=", 3)) {
			P.fake_mv = atoi(line + 3);
		} else if (!strcmp(line, "charger=charger")) {
			P.fake_charger = POWER_CHARGER_CHARGER;
		} else if (!strcmp(line, "charger=usb")) {
			P.fake_charger = POWER_CHARGER_USB;
		} else if (line[0] && line[0] != '#') {
			say("%s: bad line %s", TEST_CFG, line);
		}
	}
	fclose(f);
	return charger_start;
}
#endif

int powerd_start(void) {
	struct power_battery_profile prof;
	struct policy_cfg cfg;
	uint32_t now = now_ms();
	bool charger_start = false;

	/* Both log through hal_log, straight to the UART: before powerd's own lines, which they would
	   cut while the console still sends them. */
	int ret = display_init();
	P.wdt = watchdog_register("powerd", WDT_TIMEOUT_MS);
	if (ret < 0)
		say("display failed %d", ret);
	P.bus = bus_open(BUS_EP_POWERD, 0);
	if (!P.bus)
		say("bus open failed %d", -errno);
	else
		bus_subscribe(P.bus, BUS_TOPIC_PLAYBACK);
#ifdef FW89_DEBUG
	charger_start = test_cfg();
#endif
	power_battery_profile(&prof);
	gauge_init(&P.gauge, &prof);
	read_cfg(&cfg);
	policy_init(&P.pol, &cfg, now);
	P.charger = charger_now();
	P.start = charger_start ? POWER_START_CHARGER : power_start_reason();
	sample(now);

	int mode = policy_start_mode(
	        (enum power_start)P.start, charging(), P.bat.raw_mv, prof.start_min_mv);
	say("start mode=%s reason=%s mv=%u", mode_name(mode),
	        power_start_name((enum power_start)P.start), P.bat.raw_mv);
	if (charging())
		charge_log("start mode=%s reason=%s mv=%u", mode_name(mode),
		        power_start_name((enum power_start)P.start), P.bat.raw_mv);
	if (mode == POWERD_MODE_CHARGE)
		power_charge_only();
	P.next_log = now;
	if (mode < 0)
		powerd_shutdown("battery-low-at-start");
	P.mode = (uint8_t)mode;
	P.pol.charge_mode = mode == POWERD_MODE_CHARGE;

	pthread_attr_t attr;
	pthread_t th;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, STACK_SIZE);
	ret = pthread_create(&th, &attr, thread, NULL);
	pthread_attr_destroy(&attr);
	if (ret != 0) {
		say("thread failed %d", -ret);
		return -ret;
	}
	pthread_setname_np(th, "powerd");
	pthread_detach(th);
	return mode;
}

void powerd_wait_normal(void) {
	pthread_mutex_lock(&P.lock);
	while (P.mode == POWERD_MODE_CHARGE)
		pthread_cond_wait(&P.mode_cv, &P.lock);
	pthread_mutex_unlock(&P.lock);
}

#ifdef FW89_DEBUG
/* The thread's stack high-water mark (NuttX's /proc/self/stack), after the deepest steps of a
   switch-off or restart; restart_test.py checks it. */
static void stack_report(bool restart) {
	FILE *f = fopen("/proc/self/stack", "r");
	long size = -1, used = -1;
	char line[48];

	if (!f)
		return;
	while (fgets(line, sizeof(line), f)) {
		sscanf(line, "StackSize: %ld", &size);
		sscanf(line, "StackUsed: %ld", &used);
	}
	fclose(f);
	say("stack %ld of %ld before the %s", used, size, restart ? "restart" : "switch-off");
}
#endif

/* Everything but the last step of a switch-off or a restart: the UI told, audio stopped, sync. */
static void wind_down(const char *reason, bool restart) {
	pthread_mutex_lock(&shutdown_lock); /* never unlocked: one switch-off */
	struct powerd_shutdown s = {.restart = restart};
	snprintf(s.reason, sizeof(s.reason), "%s", reason);
	say("%s %s", restart ? "restart" : "shutdown", reason);
	publish(POWERD_EVT_SHUTDOWN, &s, sizeof(s));
	bluetooth_shutdown();
	if (P.bus && strcmp(reason, "request") != 0)
		usleep(SHUTDOWN_UI_MS * 1000u);
	if (P.bus) {
		struct audiod_msg stop = {0};
		struct bus_msg reply;
		bus_call(P.bus, BUS_EP_AUDIOD, AUDIOD_REQ_STOP, &stop, sizeof(stop), &reply, STOP_TIMEOUT);
	}
	say("sync");
	sync();
#ifdef FW89_DEBUG
	stack_report(restart);
#endif
}

void powerd_shutdown(const char *reason) {
	wind_down(reason, false);
#ifdef FW89_DEBUG
	if (strcmp(reason, "request") == 0)
		power_off_with_console_drain();
#endif
	power_off();
}

void powerd_restart(const char *reason) {
	wind_down(reason, true);
	power_restart();
}
