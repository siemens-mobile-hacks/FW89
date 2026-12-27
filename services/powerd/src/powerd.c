/* SPDX-License-Identifier: MIT */
/*
 * powerd on the phone (powerd/powerd.h): one thread reads the battery, follows the charger,
 * runs the policy (core.h) and answers the bus. It owns the backlight; the UI tells it about keys
 * and shows its alerts.
 */
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <bluetooth/service.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include <audiod/audiod.h>
#include <platform/board.h>
#include <platform/accessory.h>
#include <platform/cpu.h>
#include <platform/display.h>
#include <platform/flashmap.h>
#include <platform/dsp.h>
#include <platform/logs.h>
#include <platform/paths.h>
#include <platform/pmic.h>
#include <platform/power.h>
#include <platform/updater.h>
#include <platform/watchdog.h>
#include <powerd/off_limit.h>
#include <storaged/storaged.h>
#include <telephony/cell.h>
#include <telephony/telephony.h>

#include "core.h"
#ifdef FW89_TELEPHONY
#include "crystal.h"
#endif
#include "vibration.h"
#include "io.h"
#include "power_settings.h"

#define STACK_SIZE       16384 /* the switch-off's sync reaches sieffs, 7.7 KB seen on a phone */
#define SAMPLER_STACK    4096
#define IO_FLUSH_MS      6000u  /* the writer's queue before the switch-off's sync: a reclaim is 2 s */
#define USE_MS           3600000u /* the power summary, while nothing changes */
#define USE_MIN_MS       600000u  /* no summary of a shorter stretch */
#define SAMPLE_MS        5000u  /* battery readings: the stock gauge's tick (battery.md fact 40) */
#define PUBLISH_MS       60000u /* the battery state at least this often */
#define LOOP_MS          500u   /* while a charger is in: the charging checks */
#define CHARGER_WAIT_MS  3600000u /* the charger events' forwarder, between empty waits */
#define START_CONFIRM_MS 400u   /* between the readings of a low start */
#define WDT_TIMEOUT_MS   10000u
#define MUSIC_SAVE_MS    8000  /* mediad's queue at switch-off; OFF_LIMIT_MS bounds all of it */
#define STOP_TIMEOUT     2500 /* audiod's stop at switch-off, a recording's last write in it */
/* A charger already attached won't generate a new insertion edge after switch-off. */
#define OFFLINE_REQUEST FW89_VAR "/.offline-charge"
#define USB_SAVE_MS     180000
#define SHUTDOWN_UI_MS  1000  /* the UI's shutdown screen, when powerd switches off by itself */
#define DSP_RETRY_MS    5000u /* the next try to idle a DSP that is in use */
#define DSP_HELD_MS     60000u /* the same with the screen on, where the user mostly stays */
#define DSP_FREE_MS     4000u /* the DSP stays ready for the next sound (doc/hw/dsp-boot.md fact 13) */
#define TEST_CFG        FW89_VAR "/powerd-test.cfg"
#define CHARGE_LOG_MAX  65536L
#define CHARGE_LOG_MS   60000u

static struct {
	pthread_mutex_t lock; /* the state below, for powerd_wait_normal() and the status */
	pthread_cond_t mode_cv;
	struct bus *bus;
	struct gauge gauge;
	struct gauge_diag diag;
	struct charge_display disp;
	struct charger_settle settle;
	uint8_t start_reads;
	struct policy pol;
	struct powerd_battery bat;
	uint8_t mode;
	uint8_t start;
	enum power_charger charger;
	int fake_mv;      /* 0: off */
	struct power_battery_cutoffs cutoffs;
	int cutoff_said; /* the idle one last logged */
	struct cutoff_follow follow;
	bool learned;     /* the cut-offs come from this session's bursts */
	int save_step;    /* gauge_save_step() at the last save */
	bool raw_rested;  /* the gauge's last reading was a conversion between transmit bursts */
	int fake_charger; /* 0: off, else enum power_charger */
	int fake_temp;    /* 0: off, -1: a failed reading, else 0.1 K */
	struct charge chg;
	struct charge_end end;
	uint32_t next_charge;
	struct charge_report report;
	int charge_ret;       /* power_charge_request()'s last result */
	unsigned charge_code; /* the code last asked for */
	bool call_busy;       /* a call: the stock's layer-1 state 0x10 (fact 43, D98) */
	uint8_t last_fault;   /* the last FAULT's reason, 0 none */
	uint32_t last_fault_s;
	uint8_t hist_state, hist_reason;
	unsigned hist_n, hist_head;
	struct powerd_charge_change hist[POWERD_CHARGE_HISTORY];
	bool playing;
	bool dsp_busy_said; /* "dsp busy" once per screen-off, not at every retry */
	uint32_t dsp_next;
	bool dsp_armed;  /* something changed since the last try to idle the DSP */
	bool dsp_now;    /* the screen went off: without waiting DSP_FREE_MS */
	int chg_fd[2];   /* charger events, from the forwarder thread (charger_forward()) */
	uint32_t next_sample, last_publish;
	int wdt;
	uint32_t next_log;
	struct cpu_snapshot log_cpu;
	bool log_cpu_valid;
#ifdef CPU_SCCU_SLEEP
	uint32_t use_since; /* the power summary's (power_use()) */
	struct cpu_snapshot use_cpu;
	struct cpu_sleep_stats use_sleep;
	bool use_dark, use_supplied;
	uint8_t use_percent;
#endif
} P = {.lock = PTHREAD_MUTEX_INITIALIZER, .mode_cv = PTHREAD_COND_INITIALIZER, .wdt = -1};

static pthread_mutex_t shutdown_lock = PTHREAD_MUTEX_INITIALIZER;

/* The battery sampler (D107): its own thread on the charging tick while a charger is in. */
static struct {
	pthread_mutex_t lock;
	pthread_cond_t cv;
	bool want;          /* a charger is in */
	uint32_t period_ms; /* the cycle asked for */
	struct amc amc;
	struct amc_health health;
	bool have;     /* amc.last holds a cycle with a battery sample since the charger came */
	int start_ret; /* power_tick_start()'s last result */
} A = {.lock = PTHREAD_MUTEX_INITIALIZER,
        .cv = PTHREAD_COND_INITIALIZER,
        .health = {.q = CHARGE_Q_MAX, .period_ms = AMC_FAST_MS},
        .period_ms = AMC_FAST_MS};

/* log false: the serial console only (platform_log_console). */
static void vsay(bool log, const char *fmt, va_list ap) {
	static const char prefix[] = "powerd: ";
	char line[136];
	size_t at = sizeof(prefix) - 1;

	memcpy(line, prefix, at);
	int n = vsnprintf(line + at, sizeof(line) - at - 1, fmt, ap);
	if (n < 0)
		return;
	if (n > (int)(sizeof(line) - at) - 2)
		n = (int)(sizeof(line) - at) - 2;
	line[at + (size_t)n] = '\n';
	line[at + (size_t)n + 1] = '\0';
	if (log)
		printf("%s", line);
	fflush(stdout);
	if (!log)
		platform_log_console(line, at + (size_t)n + 1);
	/* Sent before anything else logs (hal_log goes straight to the UART) or the CPU stops. */
	tcdrain(STDOUT_FILENO);
}

__attribute__((format(printf, 1, 2))) static void say(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsay(true, fmt, ap);
	va_end(ap);
}

__attribute__((format(printf, 2, 3))) static void say_if(bool log, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsay(log, fmt, ap);
	va_end(ap);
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

static int32_t setting(int id) {
	return powerd_setting_get(id);
}

static void read_cfg(struct policy_cfg *cfg) {
	cfg->brightness = (uint8_t)setting(POWERD_SET_BRIGHTNESS);
	cfg->backlight_ms = (uint32_t)setting(POWERD_SET_BACKLIGHT_S) * 1000u;
	cfg->autolock_ms = (uint32_t)setting(POWERD_SET_AUTOLOCK_S) * 1000u;
	flashmap_set_erase_suspend(setting(POWERD_SET_ERASE_SUSPEND));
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
	if (ret == 0) {
		*raw = b.mv;
		P.raw_rested = !b.burst;
	}
	/* The session's first readings with their ADC codes: a bad one after a reset (the owner's
	   3600 mV after a watchdog switch-off) can then be told from a conversion fault. */
	if (P.start_reads < GAUGE_WINDOW) {
		P.start_reads++;
		say("first reading %d mv=%d nominal=%d codes=%u,%u cal=%d ret=%d", P.start_reads,
		        ret == 0 ? b.mv : -1, ret == 0 ? b.mv_nominal : -1, ret == 0 ? b.normal : 0,
		        ret == 0 ? b.inverted : 0, ret == 0 && b.calibrated, ret);
	}
	return ret;
}

static void apply(uint32_t act, uint32_t now);
#ifdef CPU_SCCU_SLEEP
static void power_use(uint32_t now);
#endif

static void backlight(bool fresh, uint32_t now);

/* As the stock, the light follows the battery's voltage where the phone's EEPROM says so. */
static void scale_light(void) {
	const struct power_light_scale *s = power_light_scale();
	if (display_backlight_scale(power_light_percent(s->display, P.bat.mv),
	            power_light_percent(s->keypad, P.bat.mv)) &&
	        P.pol.screen != POWERD_SCREEN_OFF)
		backlight(true, now_ms());
}

static void publish_battery(bool changed) {
	static struct powerd_battery logged;
	/* The charging's state alone is charge_report()'s to log. */
	bool log = P.bat.percent != logged.percent || P.bat.charging != logged.charging ||
	           P.bat.charger != logged.charger || P.bat.alert != logged.alert ||
	           P.bat.fake != logged.fake;
	if (changed && log)
		logged = P.bat;
	if (changed)
		say_if(log, "battery mv=%u raw=%u offset=%d load=%u capacity=%u percent=%u charger=%s alert=%s%s",
		        P.bat.mv, P.bat.raw_mv, P.bat.offset_mv, P.bat.loaded, P.bat.capacity,
		        P.bat.percent, power_charger_name(P.bat.charger), policy_alert_name(P.bat.alert),
		        P.bat.fake ? " fake" : "");
	if (changed)
		scale_light();
	publish(POWERD_EVT_BATTERY, &P.bat, sizeof(P.bat));
	P.last_publish = now_ms();
}

/* While a charger powers the phone the gauge reads the AMC cycle's L, as the stock's GetAkku(0, 6)
   (battery.md fact 40); before the first cycle, and else, a reading of its own. */
static int gauge_reading(int *raw) {
	P.raw_rested = false;
	if (policy_reads_cycle(P.charger, P.chg.state, P.chg.reason)) {
		pthread_mutex_lock(&A.lock);
		bool have = A.have;
		int low = A.amc.last.low;
		pthread_mutex_unlock(&A.lock);
		if (have) {
			*raw = low;
			return 0;
		}
	}
	return read_mv(raw);
}

static int curve_percent(int mv) {
	return mv > 0 ? gauge_shown(gauge_capacity(&P.gauge.prof, mv)) : -1;
}

/* The level shown (D121, amendment): the gauge's, rising while charging. */
static int shown_percent(const struct powerd_battery *b, uint32_t now) {
	struct display_in in = {.supplied = b->charging,
	        .state = charge_end_state(&P.end, &P.chg),
	        .path = P.chg.path,
	        .duty = P.chg.duty,
	        .ended = charge_end_rounds(&P.end),
	        .rest_pct = curve_percent(P.end.rest_mv),
	        .gauge_pct = b->percent,
	        .l_pct = P.chg.last_low > 0 ? curve_percent(P.chg.last_low - charge_lift_mv(&P.chg))
	                                    : -1,
	        .volt_pct = curve_percent(b->mv)};
	return shown_update(&P.disp, &in, now);
}

/* The gauge and its cut-offs for the next start; a faked battery isn't the phone's. */
static void save_gauge(void) {
	if (!P.fake_mv && !P.fake_charger && !P.fake_temp && P.learned)
		powerd_state_save(POWERD_STATE_CUTOFFS, cutoff_pack(P.cutoffs));
	if (!P.fake_mv && !P.fake_charger && !P.fake_temp && !gauge_seeding(&P.gauge))
		powerd_state_save(POWERD_STATE_GAUGE, gauge_pack(&P.gauge));
}

#define CUTOFF_SAY_MV 10

static void say_cutoffs(const char *from) {
	P.cutoff_said = P.cutoffs.idle;
	say("empty voltage idle=%u loaded=%u from %s", P.cutoffs.idle, P.cutoffs.loaded, from);
}

static void use_cutoffs(struct power_battery_cutoffs c) {
	P.cutoffs = c;
	P.gauge.prof.cutoff_mv = c.idle;
}

/* FW89's own, else the phone's stock's, else the board's default. */
static void start_cutoffs(void) {
	struct power_battery_cutoffs saved = cutoff_unpack(powerd_state_get(POWERD_STATE_CUTOFFS));
	struct power_battery_cutoffs c = saved.idle ? saved : power_battery_stock_cutoffs();

	use_cutoffs(cutoff_start(&P.gauge.prof, c));
	bool taken = c.idle && c.idle == P.cutoffs.idle && c.loaded == P.cutoffs.loaded;
	say_cutoffs(!taken ? "the board" : saved.idle ? "FW89" : "the stock");
}

#ifdef FW89_TELEPHONY
static void follow_cutoffs(int dk) {
	struct cutoff_drop d;

	if (P.fake_mv || dk <= 0 || !cutoff_follow(&P.follow, &P.gauge.prof, &P.cutoffs, dk, &d))
		return;
	P.learned = true;
	use_cutoffs(P.cutoffs);
	if (abs(P.cutoffs.idle - P.cutoff_said) >= CUTOFF_SAY_MV) {
		say("bursts drop=%d band=%u pcl=%u temp=%d", d.mv, d.band, d.pcl, dk);
		say_cutoffs("bursts");
	}
}
#endif

/* raw, a reading between transmit bursts, and the lowest in them since the last one; with a supply
   that charges neither says how the battery is. */
static uint32_t bursts(struct powerd_battery *b, int raw, uint32_t now) {
	int low = 0;
	unsigned int n = power_battery_burst_low(&low);

	if (b->charging) {
		policy_rested_forget(&P.pol);
		return 0;
	}
	policy_rested(&P.pol, raw, now);
#ifdef FW89_TELEPHONY
	struct cutoff_drop d = {.mv = raw - low};
	if (n >= CUTOFF_BURSTS_MIN && P.charger == POWER_CHARGER_NONE &&
	        telephony_transmit_level(&d.band, &d.pcl))
		cutoff_drop_add(&P.follow, d);
#endif
	int high = policy_rested_high(&P.pol);
	uint32_t off = n ? policy_collapse(&P.pol, &P.gauge, b, low, high) : 0;
	if (off)
		say("battery collapses in transmit bursts: low=%d of %u high=%d", low, n, high);
	return off;
}

static void sample(uint32_t now) {
	int raw = 0;

	P.next_sample = now + SAMPLE_MS;
	struct power_temperature t;
	int dk = power_temperature_read(&t) == 0 ? t.dk : 0;
#ifdef CPU_SCCU_SLEEP
	cpu_sleep_temperature(dk);
#endif
#ifdef FW89_TELEPHONY
	crystal_tune(dk);
#endif
	(void)dk;
	if (gauge_reading(&raw) < 0)
		raw = -1;
	struct powerd_battery b = P.bat;
	bool loaded = P.pol.screen != POWERD_SCREEN_OFF || P.playing || display_torch_on();
	b.charge = charge_end_state(&P.end, &P.chg);
	b.charge_reason = P.chg.reason;
	uint32_t act = policy_sample(&P.pol, &P.gauge, &b, raw, P.charger, loaded, now);
	if (raw >= 0 && !gauge_seeding(&P.gauge) && gauge_save_step(&P.gauge) != P.save_step) {
		P.save_step = gauge_save_step(&P.gauge);
		save_gauge();
	}
	/* A reading taken in a burst can't say how the battery is between them: the next one will. */
	if (b.charging || (P.raw_rested && raw >= 0))
		act |= bursts(&b, raw, now);
#ifdef FW89_TELEPHONY
	follow_cutoffs(P.fake_temp ? P.fake_temp : dk);
#endif
	b.fake = P.fake_mv || P.fake_charger || P.fake_temp;
	if (raw >= 0)
		b.percent = (uint8_t)shown_percent(&b, now);
	if (raw >= 0 && P.charger == POWER_CHARGER_NONE && !gauge_seeding(&P.gauge)) {
		int volt = curve_percent(P.gauge.median);
		if (gauge_diag_due(&P.diag, b.percent, volt, now))
			say("gauge differs shown=%u volt=%d est=%d mv=%u median=%u load=%u offset=%d/%d "
			    "capacity=%u",
			        b.percent, volt, curve_percent(b.mv), b.mv, P.gauge.median, b.loaded,
			        P.gauge.offset[0], P.gauge.offset[1], b.capacity);
	}

	pthread_mutex_lock(&P.lock);
	bool changed = b.percent != P.bat.percent || b.charging != P.bat.charging ||
	               b.charger != P.bat.charger || b.alert != P.bat.alert || b.fake != P.bat.fake ||
	               b.charge != P.bat.charge || b.charge_reason != P.bat.charge_reason;
	P.bat = b;
	pthread_mutex_unlock(&P.lock);
	if (changed || (raw >= 0 && now - P.last_publish >= PUBLISH_MS))
		publish_battery(changed);
	apply(act, now);
#ifdef CPU_SCCU_SLEEP
	power_use(now);
#endif
}

#ifdef FW89_DEBUG
/* A faked value: start the gauge again from the next reading. */
static void resample(uint32_t now) {
	gauge_reset(&P.gauge);
	sample(now);
}
#endif

/* --- Charging supervision (doc/powerd.md, "Charging supervision") --------------------------- */

static void charge_publish(void) {
	pthread_mutex_lock(&P.lock);
	uint8_t state = charge_end_state(&P.end, &P.chg);
	bool changed = P.bat.charge != state || P.bat.charge_reason != P.chg.reason;
	P.bat.charge = state;
	if (P.chg.state == POWERD_CHARGE_FAULT)
		P.bat.charging = false; /* publish the fault before the next ADC sample */
	P.bat.charge_reason = P.chg.reason;
	pthread_mutex_unlock(&P.lock);
	if (changed)
		publish_battery(true);
}

__attribute__((format(printf, 1, 2))) static void charge_log(const char *fmt, ...);

static uint32_t uptime_s(void) {
	return now_ms() / 1000u;
}

/* A change of state or reason: the RAM history and the charging log's file (doc/powerd.md,
   "Charging diagnostics"). */
static void charge_history(void) {
	if (P.chg.state == P.hist_state && P.chg.reason == P.hist_reason)
		return;
	P.hist_state = P.chg.state;
	P.hist_reason = P.chg.reason;
	if (P.chg.state == POWERD_CHARGE_FAULT) {
		P.last_fault = P.chg.reason;
		P.last_fault_s = uptime_s();
	}
	P.hist_head = (P.hist_head + 1) % POWERD_CHARGE_HISTORY;
	P.hist[P.hist_head] = (struct powerd_charge_change){.s = uptime_s(),
	        .state = P.chg.state,
	        .reason = P.chg.reason,
	        .path = P.chg.path,
	        .code = (uint8_t)P.charge_code};
	if (P.hist_n < POWERD_CHARGE_HISTORY)
		P.hist_n++;
	charge_log("charge state=%s reason=%s path=%s code=%u high=%d low=%d temp=%d",
	        charge_state_name(P.chg.state), charge_reason_name(P.chg.reason),
	        charge_path_name(P.chg.path), P.charge_code, P.chg.last_high, P.chg.last_low,
	        P.chg.last_dk);
}

static void dk_text(char *buf, size_t len, int dk) {
	if (dk >= 0)
		snprintf(buf, len, "%d", dk);
	else
		snprintf(buf, len, "-");
}

/* A rest time for the logs: -1 when no pulse came before. */
static long rest_text(uint32_t ms) {
	return ms == CHARGE_REST_NONE ? -1L : (long)ms;
}

static uint16_t rest16(uint32_t ms) {
	return (uint16_t)(ms > 0xFFFFu ? 0xFFFFu : ms);
}

/* The lines of a check (say() keeps 126 characters): the state, the timer, the step. All of them
   on the serial console; what (charge_report()) says which go into the system log. */
static void charge_say(unsigned what) {
	bool detail = what & CHARGE_REPORT_DETAIL;
	char board[12], battery[12];
	const struct charge_step *s = &P.chg.step;
	dk_text(board, sizeof(board), P.chg.last_dk);
	dk_text(battery, sizeof(battery),
	        P.chg.last_dk >= 0 ? P.chg.last_dk - CHARGE_TB_OFFSET_DK : -1);
	say_if(what & CHARGE_REPORT_STATE,
	    "charge state=%s reason=%s path=%s code=%u current=%u duty=%d high=%d low=%d temp=%s "
	    "battery=%s",
	        charge_state_name(P.chg.state), charge_reason_name(P.chg.reason),
	        charge_path_name(P.chg.path), P.charge_code, P.chg.current, P.chg.duty, P.chg.last_high,
	        P.chg.last_low, board, battery);
	say_if(detail, "charge timer ticks=%lu deadline=%lu q=%u busy=%d request=%u ret=%d",
	        (unsigned long)P.chg.ticks, (unsigned long)P.chg.deadline, P.chg.step.q, P.call_busy,
	        P.chg.request, P.charge_ret);
	say_if(detail, "charge step q=%u target=%d e=%d duty=%d>%d samples=%u in-pulse=%u "
	    "bursts=%u rest=%ld low-rest=%ld",
	        s->q, s->target, s->e, s->duty_before, s->duty_after, s->samples, s->in_pulse,
	        s->bursts, rest_text(s->rest_min), rest_text(s->low_rest));
}

/* A check worth a line: what the regulator saw and did, to the log's file. */
static void charge_step_log(uint32_t now) {
	static uint8_t state;
	static uint32_t last;
	if (!charge_check_due(&P.chg, &state, &last, now))
		return;
	const struct charge_step *s = &P.chg.step;
	charge_log("check state=%s path=%s q=%u target=%d e=%d duty=%d>%d samples=%u in-pulse=%u "
	           "bursts=%u rest=%ld low-rest=%ld high=%d low=%d%s",
	        charge_state_name(P.chg.state), charge_path_name(P.chg.path), s->q, s->target, s->e,
	        s->duty_before, s->duty_after, s->samples, s->in_pulse, s->bursts,
	        rest_text(s->rest_min), rest_text(s->low_rest), P.chg.last_high, P.chg.last_low,
	        s->pulse_l ? " l=in-pulse" : "");
}

/* The request now to platform/power, then the pulses' timing in ticks; a refused or failed
   current is a fault (D98). */
static bool charge_output_apply(void) {
	unsigned int req = charge_output(&P.chg), code = 0, on, off;
	int ret = power_charge_request(req, &code);
	bool changed = ret != P.charge_ret;
	P.charge_ret = ret;
	P.charge_code = req != 0 ? code : 0;
	if (ret < 0 && req != 0) {
		charge_fault(&P.chg, POWERD_CHARGE_REFUSED);
		P.charge_ret = power_charge_request(0, NULL);
		P.charge_code = 0;
		changed = true;
	} else if (req != 0) {
		charge_pulse_ticks(&P.chg, &on, &off);
		power_charge_pulse(on, off);
	}
	return changed;
}

/* The gauge's capacity after a change outside a reading (the charging status), and the level
   shown from it: the same estimate as a reading's, never the gauge's level alone (the log's
   percent=80 between readings at 99). */
static void gauge_refresh(void) {
	if (P.gauge.capacity < 0)
		return;
	struct powerd_battery b = P.bat;
	b.capacity = (uint8_t)P.gauge.capacity;
	b.percent = (uint8_t)gauge_percent(&P.gauge);
	b.charge = charge_end_state(&P.end, &P.chg);
	b.percent = (uint8_t)shown_percent(&b, now_ms());
	pthread_mutex_lock(&P.lock);
	bool changed = b.percent != P.bat.percent;
	P.bat.percent = b.percent;
	P.bat.capacity = b.capacity;
	pthread_mutex_unlock(&P.lock);
	if (changed)
		publish_battery(true);
}

/* Applies the state machine's request and logs it. */
static void charge_apply(bool changed, bool check) {
	if (charge_output_apply())
		changed = true;
	pthread_mutex_lock(&A.lock);
	A.period_ms = charge_amc_period(&P.chg);
	pthread_mutex_unlock(&A.lock);
	charge_history();
	uint32_t now = now_ms();
	unsigned what = charge_report(&P.report, &P.chg, P.charge_ret, check, now);
	if (changed || check)
		charge_say(what);
	if (what & CHARGE_REPORT_STEP)
		charge_log("steady code=%u current=%u high=%d low=%d", P.charge_code, P.chg.current,
		        P.chg.last_high, P.chg.last_low);
	if (check && P.chg.step.peak)
		say_if(what & CHARGE_REPORT_PEAK, "charge peak limit=%s high=%d duty %d>%d",
		        charge_peak_name(P.chg.step.peak), P.chg.last_high, P.chg.step.duty_before,
		        P.chg.duty);
	if (what & CHARGE_REPORT_SUM) {
		say("charge %lu s: state=%s checks=%u changes=%u peaks=%u high=%d low=%d duty=%d temp=%d "
		    "ticks=%lu q=%u",
		        (unsigned long)((now - P.report.since) / 1000u), charge_state_name(P.chg.state),
		        P.report.checks, P.report.changes, P.report.peaks, P.report.high, P.report.low,
		        P.chg.duty, P.chg.last_dk, (unsigned long)P.chg.ticks, P.chg.step.q);
		charge_report_next(&P.report, now);
	}
	charge_publish();
}

static bool read_temperature(int *dk) {
	if (P.fake_temp) {
		*dk = P.fake_temp;
		return P.fake_temp > 0;
	}
	struct power_temperature t;
	if (power_temperature_read(&t) < 0)
		return false;
	*dk = t.dk;
	return true;
}

static bool channel_open(void) {
#ifdef FW89_TELEPHONY
	return telephony_dedicated();
#else
	return false;
#endif
}

/* What a check found out about the charge's end, once each. */
static void charge_end_say(const struct charge *was, bool ended) {
	const struct charge *c = &P.chg;
	const struct charge_probe *p = &c->probe;
	char line[96];
	if (p->limited != was->probe.limited || p->unlimited != was->probe.unlimited) {
		snprintf(line, sizeof(line), "steady current %s rest=%d code2=%d code4=%d",
		        p->unlimited ? "NOT limited" : "limited", p->rest, p->low, p->top);
		say("charge %s", line);
		charge_log("%s", line);
	}
	if (p->held && !was->probe.held) {
		snprintf(line, sizeof(line), "steady current stays at 150 rest=%d code2=%d", p->rest,
		        p->low);
		say("charge %s", line);
		charge_log("%s", line);
	}
	if (ended) {
		snprintf(line, sizeof(line), "ended %s rest=%d", P.end.full ? "full" : "early",
		        P.end.rest_mv);
		say("charge %s", line);
		charge_log("%s", line);
	}
	if (c->restart && !was->restart) {
		say("charge starts again below %d", c->restart);
		charge_log("starts again below %d", c->restart);
	}
}

static bool charge_check_early(void) {
	bool radio = telephony_radio_on();
	pthread_mutex_lock(&A.lock);
	bool early = A.have && charge_early(&P.chg, &A.amc.last, radio);
	pthread_mutex_unlock(&A.lock);
	return early;
}

/* Every CHARGE_TICK_MS while a supply is in, or as soon as the probe has seen enough: a fresh
   temperature, then the check. */
static void charge_check(uint32_t now) {
	if (!P.chg.present)
		return;
	uint32_t since = CHARGE_TICK_MS;
	if ((int32_t)(now - P.next_charge) < 0) {
		if (!charge_check_early())
			return;
		since -= P.next_charge - now;
	}
	P.next_charge = now + CHARGE_TICK_MS;
	struct charge_in in = {.dk = -1,
	        .busy = P.call_busy,
	        .channel = channel_open(),
	        .radio = telephony_radio_on()};
	pthread_mutex_lock(&A.lock);
	in.q = amc_health(&A.health, A.period_ms, now);
	in.cycles = A.health.cycles;
	in.cycle = A.amc.last;
	in.cycle.high = amc_take_high(&A.amc);
	if (!A.have)
		in.cycle.low = in.cycle.high = -1;
	pthread_mutex_unlock(&A.lock);
	in.temp_ok = read_temperature(&in.dk);
	struct charge was = P.chg;
	bool changed = charge_tick(&P.chg, &in, now);
	charge_end_say(&was, charge_end_tick(&P.end, &P.chg, &in.cycle));
	charge_apply(changed, true);
	charge_step_log(now);
	if (P.chg.step.peak) {
		charge_log("peak limit=%s high=%d duty %d>%d", charge_peak_name(P.chg.step.peak),
		        P.chg.last_high, P.chg.step.duty_before, P.chg.duty);
	}
	if (P.charger != POWER_CHARGER_NONE) {
		gauge_charge_end(&P.gauge, &P.end, &P.chg, since);
		gauge_refresh();
	}
}

/* The PMIC's charging events change nothing, as in the stock (charging.md facts 7, 40; D107):
   the charger thread has cleared CHARGE_CONTROL bit 3 already. */
static void charge_events_in(uint32_t events) {
	uint32_t bad = events & (POWER_CHARGER_EVT_OVERVOLTAGE | POWER_CHARGER_EVT_SHORT |
	                                POWER_CHARGER_EVT_UNEXPECTED);
	if (!bad || !P.chg.present)
		return;
	say("charge pmic events 0x%lx, charging goes on", (unsigned long)bad);
	charge_log("pmic events=0x%lx%s%s%s high=%d low=%d", (unsigned long)bad,
	        bad & POWER_CHARGER_EVT_OVERVOLTAGE ? " battery-overvoltage" : "",
	        bad & POWER_CHARGER_EVT_SHORT ? " short" : "",
	        bad & POWER_CHARGER_EVT_UNEXPECTED ? " unexpected" : "", P.chg.last_high,
	        P.chg.last_low);
}

/* The end of each pass of the sampler, under A.lock. */
static void sampler_passed(uint32_t now) {
	amc_health(&A.health, A.period_ms, now);
	if (amc_end(&A.amc, now) > 0) {
		amc_health_cycle(&A.health, now);
		A.have = true;
	}
}

/* The sampler thread (D107; core.h, "The AMC cycle"): the tick's interrupt converts, this thread
   sorts the samples into cycles. */
static void *sampler(void *arg) {
	(void)arg;
	uint32_t mask[(AMC_LAP + 31) / 32];
	bool said = false;
	amc_mask(mask);
	for (;;) {
		pthread_mutex_lock(&A.lock);
		while (!A.want)
			pthread_cond_wait(&A.cv, &A.lock);
		amc_init(&A.amc, A.period_ms, now_ms());
		amc_health_init(&A.health, A.period_ms, now_ms());
		A.have = false;
		pthread_mutex_unlock(&A.lock);
		int ret = power_tick_start();
		A.start_ret = ret;
		if (ret < 0) {
			if (!said)
				say("charge tick failed %d", ret);
			said = true;
			usleep(CHARGE_TICK_MS * 1000u);
			continue;
		}
		bool on = false;
		power_tick_sampling(mask, AMC_LAP, false);
		for (;;) {
			power_tick_wait(on ? 50 : 20);
			uint32_t now = now_ms();
			struct power_tick_sample smp[16];
			unsigned lost = 0, n = power_tick_samples(smp, 16, &lost);
			pthread_mutex_lock(&A.lock);
			bool want = A.want;
			amc_rate(&A.amc, A.period_ms);
			for (unsigned k = 0; k < n; k++)
				amc_sample(&A.amc, smp[k].mv, smp[k].pulse, smp[k].burst,
				        smp[k].since_off == UINT32_MAX
				                ? CHARGE_REST_NONE
				                : smp[k].since_off * CHARGE_OS_TICK_US / 1000u);
			sampler_passed(now);
			bool sampling = want && amc_sampling(&A.amc, now);
			pthread_mutex_unlock(&A.lock);
			if (sampling != on) {
				on = sampling;
				power_tick_sampling(mask, AMC_LAP, on);
			}
			if (!want)
				break;
		}
		power_tick_sampling(mask, AMC_LAP, false);
		power_tick_stop();
	}
	return NULL;
}

static void sampler_want(bool want) {
	pthread_mutex_lock(&A.lock);
	if (want && !A.want) { /* the last charger's readings don't count, whatever the thread does */
		amc_health_init(&A.health, A.period_ms, now_ms());
		A.have = false;
	}
	A.want = want;
	pthread_cond_broadcast(&A.cv);
	pthread_mutex_unlock(&A.lock);
}

/* --- The charging log (doc/powerd.md, "Charging log") ---------------------------------------- */

__attribute__((format(printf, 1, 2))) static void charge_log(const char *fmt, ...) {
	struct timespec ts;
	struct tm tm;
	time_t t = time(NULL);
	char stamp[24] = "-", line[200];
	clock_gettime(CLOCK_MONOTONIC, &ts);
	if (gmtime_r(&t, &tm))
		strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &tm);
	int n = snprintf(line, sizeof(line), "%s up=%lu ", stamp, (unsigned long)ts.tv_sec);
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line + n, sizeof(line) - (size_t)n, fmt, ap);
	va_end(ap);
	powerd_charge_log_line(line, CHARGE_LOG_MAX);
}

static const char *mode_name(int mode) {
	return mode == POWERD_MODE_CHARGE  ? "charge"
	       : mode == POWERD_MODE_ALARM ? "alarm"
	       : mode < 0                  ? "off"
	                                   : "normal";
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
	charge_log("mode=%s charger=%s mv=%u raw=%u percent=%u screen=%s playing=%u cpu=%s "
	           "charge=%s reason=%s temp=%d%s",
	        mode_name(P.mode), power_charger_name(P.bat.charger), P.bat.mv, P.bat.raw_mv,
	        P.bat.percent, policy_screen_name(P.pol.screen), P.playing, cpu,
	        charge_state_name(P.chg.state), charge_reason_name(P.chg.reason), P.chg.last_dk,
	        P.bat.fake ? " fake" : "");
}

#ifdef CPU_SCCU_SLEEP
/* What a long stretch with one screen state cost, two lines: every USE_MS, and at the screen's change
   once USE_MIN_MS went by (doc/powerd.md, "Power summary"). It wakes nothing: sample() asks. */
static void power_use(uint32_t now) {
	bool dark = P.pol.screen == POWERD_SCREEN_OFF, supplied = P.charger != POWER_CHARGER_NONE;
	uint32_t ms = now - P.use_since;

	if (dark == P.use_dark && supplied == P.use_supplied && ms < USE_MS)
		return;
	struct cpu_snapshot cpu;
	struct cpu_sleep_stats z;
	const struct cpu_sleep_stats *a = &P.use_sleep;
	struct cpu_load load;
	cpu_stats_snapshot(&cpu);
	cpu_sleep_stats(&z);
	if (P.use_since && ms >= USE_MIN_MS && z.slept_us >= a->slept_us && cpu_load(&P.use_cpu, &cpu, &load)) {
		char who[80] = "";
		size_t at = 0;
		for (unsigned int i = 0; i < sizeof(z.os_limit) / sizeof(z.os_limit[0]); i++) {
			uint32_t n = z.os_limit[i].n;
			for (unsigned int j = 0; j < sizeof(z.os_limit) / sizeof(z.os_limit[0]); j++)
				if (strcmp(z.os_limit[i].who, a->os_limit[j].who) == 0 && n >= a->os_limit[j].n)
					n -= a->os_limit[j].n;
			/* At least once in ten seconds, or it cost nothing worth a word. */
			if (n <= ms / 10000u)
				continue;
			int len = snprintf(who + at, sizeof(who) - at, " %s=%lu", z.os_limit[i].who, (unsigned long)n);
			if (len < 0 || (size_t)len >= sizeof(who) - at)
				who[at] = '\0';
			else
				at += (size_t)len;
		}
		say("use %lu s screen=%s charger=%s percent=%u>%u sleep=%u%% cpu=%u%% sleeps=%lu radio=%d veto=%x",
		        (unsigned long)(ms / 1000u), P.use_dark ? "off" : "on", P.use_supplied ? "in" : "none",
		        P.use_percent, P.bat.percent, (unsigned)((z.slept_us - a->slept_us) / 10u / ms),
		        load.pct, (unsigned long)(z.sleeps + z.early - a->sleeps - a->early), z.client, z.vetoes);
		say("use refused os=%lu wdt=%lu bt=%lu by%s", (unsigned long)(z.short_os - a->short_os),
		        (unsigned long)(z.short_wdt - a->short_wdt), (unsigned long)(z.short_bt - a->short_bt),
		        at ? who : " -");
	}
	P.use_since = now ? now : 1;
	P.use_cpu = cpu;
	P.use_sleep = z;
	P.use_dark = dark;
	P.use_supplied = supplied;
	P.use_percent = P.bat.percent;
}
#endif

/* --- Screen, DSP, alerts -------------------------------------------------------------------- */

/*
 * Idles the DSP DSP_FREE_MS after its last user, as the stock, and at once when the screen goes off.
 * With the screen off it is tried again DSP_RETRY_MS after a try at the earliest, and only after
 * something changed (dsp_armed): each user's change wakes powerd (the bus).
 */
static void dsp_idle(uint32_t now) {
	const bool dark = P.pol.screen == POWERD_SCREEN_OFF;
	struct dsp_info info;

	if (P.playing)
		P.dsp_now = false;
	if (P.playing || !P.dsp_armed || (int32_t)(now - P.dsp_next) < 0)
		return;
	dsp_get_info(&info);
	P.dsp_next = now + DSP_RETRY_MS;
	if (info.state < 0 || info.powered_down) { /* not booted (charge-only mode, a refused stream) */
		P.dsp_armed = false;
		return;
	}
	if (!dark && info.held) {
		P.dsp_next = now + DSP_HELD_MS;
		return;
	}
	if (!info.held && info.free_ms < DSP_FREE_MS && !P.dsp_now) {
		P.dsp_next = now + DSP_FREE_MS - info.free_ms;
		return;
	}
	P.dsp_armed = P.dsp_now = false;
	int ret = dsp_power_down();
	if (ret == -EBUSY && P.dsp_busy_said)
		return;
	P.dsp_busy_said = ret == -EBUSY;
	say("dsp %s %d", ret == 0 ? "gated" : ret == -EBUSY ? "busy" : "error", ret);
}

static void backlight(bool fresh, uint32_t now) {
	unsigned int level = policy_level(&P.pol);
	int ret = P.pol.screen == POWERD_SCREEN_DIM ? display_backlight_dim(P.pol.dim_pwm)
	                                            : display_backlight_set(level);

	if (policy_backlight_result(&P.pol, ret, fresh, now))
		say("backlight level=%u error %d%s", level, ret, P.pol.bl_retry ? ", again" : "");
}

static void apply(uint32_t act, uint32_t now) {
	if (act & POLICY_ACT_SCREEN) {
		struct powerd_screen s = {.state = P.pol.screen, .level = (uint8_t)policy_level(&P.pol)};
		backlight(true, now);
		say("screen %s level=%u", policy_screen_name(s.state), s.level);
		publish(POWERD_EVT_SCREEN, &s, sizeof(s));
		if (s.state == POWERD_SCREEN_ON)
			bluetooth_screen_on();
		powerd_io_tidy(s.state == POWERD_SCREEN_OFF && !P.playing);
		if (s.state == POWERD_SCREEN_OFF) {
			P.dsp_next = now;
			P.dsp_now = true;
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
		if (display_torch_on())
			(void)display_torch_set(false);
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

/* The stock's keypad light under the slider (doc/hw/backlight.md fact 12). A failed write leaves the
   light block to the whole on sequence, which backlight() asks for. */
static void slider(bool closed, uint32_t now) {
	say("slider %s", closed ? "closed" : "open");
	int ret = display_keypad_light(!closed);
	if (ret < 0) {
		say("keypad light error %d", ret);
		backlight(true, now);
	}
	if (!closed)
		apply(policy_activity(&P.pol, now), now);
}

static void set_mode(uint8_t mode) {
	pthread_mutex_lock(&P.lock);
	P.mode = mode;
	P.pol.charge_mode = mode != POWERD_MODE_NORMAL;
	pthread_cond_broadcast(&P.mode_cv);
	pthread_mutex_unlock(&P.lock);
	struct powerd_mode m = {.mode = mode};
	publish(POWERD_EVT_MODE, &m, sizeof(m));
}

/* removed: a PMIC event since the last call said "none", though the charger may be back by now
   (charging.md fact 77): the stock reports it at once, so the charge stops and starts again. */
static void charger_changed(uint32_t now, bool removed) {
	enum power_charger c = (enum power_charger)charger_settle_events(&P.settle,
	        removed && !P.fake_charger, charger_now(), now);
	if (c == P.charger)
		return;
	P.charger = c;
#ifndef FW89_RAMBOOT
	storaged_usb(c == POWER_CHARGER_USB);
#endif
	sampler_want(c != POWER_CHARGER_NONE);
	P.end = (struct charge_end){0};
	if (charge_present(&P.chg, c, power_charge_supported())) {
		P.next_charge = now + CHARGE_TICK_MS;
		P.last_fault = 0;
		charge_apply(true, false);
	}
	charge_log("charger %s", power_charger_name(c));
	P.next_log = now;
	/* The gauge keeps its capacity across the plug (gauge_add, battery.md facts 42, 44): a
	   reset here started it again from the voltage just after charging. */
	sample(now);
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
	int ret = powerd_setting_set(id, value);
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
		power_charger_fake(value);
		charger_changed(now, false);
		sample(now);
		return 0;
	}
	if (id == POWERD_FAKE_TEMP) {
		if (value < -1 || value > 4000)
			return -ERANGE;
		P.fake_temp = value;
		return 0;
	}
	if (id == POWERD_FAKE_EVENTS) {
		struct power_charger_event ev = {(uint32_t)value, charger_now()};
		publish(POWERD_EVT_CHARGER, &ev, sizeof(ev));
		charge_events_in((uint32_t)value);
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

static int16_t clamp16(long v) {
	return (int16_t)(v > INT16_MAX ? INT16_MAX : v < INT16_MIN ? INT16_MIN : v);
}

static void charge_diag(struct powerd_charge_diag *d) {
	int dk = P.chg.last_dk;
	*d = (struct powerd_charge_diag){
	        .state = P.chg.state,
	        .reason = P.chg.reason,
	        .path = P.chg.path,
	        .code = (uint8_t)P.charge_code,
	        .duty = (uint8_t)(P.chg.duty < 0 ? 0 : P.chg.duty),
	        .q = A.health.q,
	        .busy = P.call_busy,
	        .fault = P.last_fault,
	        .high = clamp16(P.chg.last_high),
	        .low = clamp16(P.chg.last_low),
	        .board_dk = clamp16(dk),
	        .battery_dk = clamp16(dk >= 0 ? dk - CHARGE_TB_OFFSET_DK : -1),
	        .ticks = (uint16_t)P.chg.ticks,
	        .deadline = (uint16_t)P.chg.deadline,
	        .current = (uint16_t)(P.chg.current > 0xFFFFu ? 0xFFFFu : P.chg.current),
	        .ret = clamp16(P.charge_ret),
	        .fault_s = P.last_fault_s,
	        .now_s = uptime_s(),
	        .target = clamp16(P.chg.step.target),
	        .e = clamp16(P.chg.step.e),
	        .step_q = (uint8_t)P.chg.step.q,
	        .duty_before = (uint8_t)(P.chg.step.duty_before < 0 ? 0 : P.chg.step.duty_before),
	        .samples = (uint8_t)(P.chg.step.samples > 255u ? 255u : P.chg.step.samples),
	        .in_pulse = (uint8_t)(P.chg.step.in_pulse > 255u ? 255u : P.chg.step.in_pulse),
	        .rest_min = rest16(P.chg.step.rest_min),
	        .low_rest = rest16(P.chg.step.low_rest),
	};
}

static struct powerd_update update;

void powerd_update_set(const struct powerd_update *u) {
	update = *u;
}

static void wind_down(const char *reason, bool restart);

static _Noreturn void run_update(void) {
	wind_down("update", true);
	off_limit_last();
	updater_run(update.program, update.program_size, update.request, update.capacity, update.fd);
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
#ifndef FW89_SGOLD_FULL
		case POWERD_REQ_UPDATE:
			if (!update.program)
				ret = -EINVAL;
			else if (!policy_update_allowed(&P.bat))
				ret = -EAGAIN;
			else {
				if (answer)
					bus_reply(P.bus, m, 0, NULL, 0);
				run_update();
			}
			break;
#endif
		case POWERD_REQ_VIBRATE:
			if (len != (int)sizeof(req))
				ret = -EINVAL;
			else
				ret = vibration_request(m->h.sender, req.id, req.value,
				        P.mode != POWERD_MODE_CHARGE && P.bat.alert != POWERD_ALERT_EMPTY,
				        charging() || accessory_vibra_locked());
			if (ret >= 0) {
				req.value = ret;
				ret = 0;
			}
			break;
		case POWERD_REQ_PATTERNS: {
			int ring;
			req.value = (int32_t)vibration_offered(platform_board_name(), &ring);
			req.id = ring;
			ret = 0;
			break;
		}
		case POWERD_REQ_ACTIVITY:
			apply(policy_activity(&P.pol, now), now);
			break;
		case POWERD_REQ_SCREEN_OFF:
			apply(policy_screen_off_in(&P.pol, req.value > 0 ? (uint32_t)req.value : 0, now), now);
			break;
		case POWERD_REQ_SLIDER:
			slider(req.value != 0, now);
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
			if (P.mode != POWERD_MODE_NORMAL) {
				say("switch on");
				set_mode(POWERD_MODE_NORMAL);
				if (charging())
					charge_log("switch on");
			}
			apply(policy_activity(&P.pol, now), now);
			break;
		case POWERD_REQ_ALARM:
			if (req.value && P.mode == POWERD_MODE_CHARGE) {
				say("alarm rings");
				set_mode(POWERD_MODE_ALARM);
			} else if (!req.value && P.mode == POWERD_MODE_ALARM) {
				say("alarm over");
				if (P.charger == POWER_CHARGER_NONE || !charging())
					powerd_shutdown("alarm");
				set_mode(POWERD_MODE_CHARGE);
			}
			break;
		case POWERD_REQ_FAKE:
			ret = fake(req.id, req.value, now);
			break;
		case POWERD_REQ_CHARGE_DIAG: {
			struct powerd_charge_diag d;
			charge_diag(&d);
			if (answer)
				bus_reply(P.bus, m, 0, &d, sizeof(d));
			return;
		}
		case POWERD_REQ_CHARGE_HISTORY: {
			struct powerd_charge_history h = {.count = (uint8_t)P.hist_n};
			for (unsigned i = 0; i < P.hist_n; i++)
				h.at[i] = P.hist[(P.hist_head + POWERD_CHARGE_HISTORY - i) % POWERD_CHARGE_HISTORY];
			if (answer)
				bus_reply(P.bus, m, 0, &h, sizeof(h));
			return;
		}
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
		if (m->h.type == TELEPHONY_EVT_CALL && len >= 1) {
			/* struct telephony_call's first byte: a call being set up or connected stands for the
			   stock's layer-1 state 0x10 (charging.md fact 49, D98). */
			uint8_t st = m->data[0];
			P.call_busy = st != TELEPHONY_CALL_NONE && st != TELEPHONY_CALL_ENDED;
		}
		return;
	}
	if (m->h.kind == BUS_K_SEND || m->h.kind == BUS_K_REQUEST || m->h.kind == BUS_K_CALL)
		request(m, len, now);
}

/* --- The thread ----------------------------------------------------------------------------- */

/* The charger's events from platform/power's queue to powerd's loop, which waits for the bus and
   this pipe at once. */
static void *charger_forward(void *arg) {
	(void)arg;
	for (;;) {
		struct power_charger_event ev;
		if (power_charger_wait(&ev, CHARGER_WAIT_MS))
			(void)!write(P.chg_fd[1], &ev, sizeof(ev));
	}
	return NULL;
}

/* The watchdog's view of the loop's wait (platform/watchdog.h), asked without poll(): a message
   or a charger record waiting is work; a ping is an empty record in the pipe. */
static bool wdt_pending(void *ctx) {
	(void)ctx;
	int n = 0;
	return (P.bus && bus_pending(P.bus) > 0) ||
	       (ioctl(P.chg_fd[0], FIONREAD, (unsigned long)&n) == 0 && n > 0);
}

static void wdt_ping(void *ctx) {
	(void)ctx;
	const struct power_charger_event ping = {0};
	(void)!write(P.chg_fd[1], &ping, sizeof(ping));
}

static const struct watchdog_source wdt_source = {wdt_pending, wdt_ping, NULL};

static uint32_t sooner(uint32_t a, uint32_t b) {
	return a < b ? a : b;
}

/* Waits for a message, a charger event or its next deadline (the screen's and alerts' timers,
   the battery reading, the charger's settling, the DSP's next try); while a charger is in, its
   checks run every LOOP_MS as before. */
static void *thread(void *arg) {
	(void)arg;
	bool forward = pipe(P.chg_fd) == 0 &&
	               powerd_thread("charger", POWERD_PRIORITY, SAMPLER_STACK, charger_forward) == 0;
	if (forward) {
		fcntl(P.chg_fd[0], F_SETFL, O_NONBLOCK);
		fcntl(P.chg_fd[1], F_SETFL, O_NONBLOCK);
		watchdog_source(P.wdt, &wdt_source);
	}
	P.dsp_armed = true;
	for (;;) {
		uint32_t now = now_ms();
		uint32_t wait = policy_wait_ms(&P.pol, now);
		wait = sooner(wait, (int32_t)(P.next_sample - now) > 0 ? P.next_sample - now : 0);
		wait = sooner(wait, charger_settle_wait_ms(&P.settle, now));
		if (P.chg.present || charger_now() != POWER_CHARGER_NONE || !P.bus || !forward)
			wait = sooner(wait, LOOP_MS);
		if (P.dsp_armed && !P.playing)
			wait = sooner(wait, (int32_t)(P.dsp_next - now) > 0 ? P.dsp_next - now : 0);

		struct pollfd pfd[2] = {{.fd = P.bus ? bus_fd(P.bus) : -1, .events = POLLIN},
		                        {.fd = forward ? P.chg_fd[0] : -1, .events = POLLIN}};
		watchdog_idle(P.wdt);
		poll(pfd, 2, wait == UINT32_MAX ? -1 : wait > INT32_MAX ? INT32_MAX : (int)wait);
		watchdog_beat(P.wdt);
		now = now_ms();
		struct bus_msg m;
		int len;
		for (int n = P.bus ? bus_pending(P.bus) : 0;
		        n > 0 && (len = bus_recv(P.bus, &m, 0)) != -EAGAIN; n--) {
			if (len >= 0)
				message(&m, len, now);
			P.dsp_armed = true;
		}

		struct power_charger_event ev;
		bool removed = false;
		while (forward ? read(P.chg_fd[0], &ev, sizeof(ev)) == (ssize_t)sizeof(ev)
		               : power_charger_wait(&ev, 0)) {
			if (!ev.events)
				continue; /* the watchdog's ping */
			publish(POWERD_EVT_CHARGER, &ev, sizeof(ev));
			removed |= (ev.events & POWER_CHARGER_EVT_REMOVED) != 0;
			if (!P.fake_charger)
				charge_events_in(ev.events);
			P.dsp_armed = true;
		}
		charger_changed(now, removed);
		if ((int32_t)(now - P.next_sample) >= 0)
			sample(now);
		charge_check(now);
		uint32_t act = policy_tick(&P.pol, now);
		if (act)
			P.dsp_armed = true;
		apply(act, now);
		charge_log_tick(now);
		dsp_idle(now);
	}
	return NULL;
}

#ifdef FW89_DEBUG
/* Debug builds: /data/fw89var/powerd-test.cfg, KEY=VALUE lines: start=charger, mv=N,
   charger=..., for the start-mode tests. */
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
		} else if (!strcmp(line, "start=charger-removed")) {
			/* Emulate a latched charger start with no charger at service startup. */
			charger_start = true;
			P.fake_charger = POWER_CHARGER_NONE;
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
	bool offline = false;
	enum power_start reason = power_start_reason();

	/* Both log through hal_log, straight to the UART: before powerd's own lines, which they would
	   cut while the console still sends them. */
	int ret = display_init();
	P.wdt = watchdog_register("powerd", WDT_TIMEOUT_MS);
	if (ret < 0)
		say("display failed %d", ret);
	accessory_init();
	int vibra = vibration_start(platform_board_name());
	if (vibra)
		say("no vibration thread: %d", vibra);
	P.bus = bus_open(BUS_EP_POWERD, 0);
	if (!P.bus)
		say("bus open failed %d", -errno);
	else {
		bus_subscribe(P.bus, BUS_TOPIC_PLAYBACK);
		bus_subscribe(P.bus, BUS_TOPIC_TELEPHONY);
	}
	powerd_io_start(P.bus);
#ifdef FW89_DEBUG
	if (test_cfg())
		reason = POWER_START_CHARGER;
	if (P.fake_charger)
		power_charger_fake(P.fake_charger);
#endif
	power_battery_profile(&prof);
	gauge_init(&P.gauge, &prof);
	start_cutoffs();
	gauge_restore(&P.gauge, powerd_state_get(POWERD_STATE_GAUGE));
	shown_init(&P.disp);
	charge_init(&P.chg);
	read_cfg(&cfg);
	policy_init(&P.pol, &cfg, now);
	P.charger = charger_now();
	charger_settle_init(&P.settle, P.charger);
#ifndef FW89_RAMBOOT
	storaged_usb(P.charger == POWER_CHARGER_USB);
#endif
	sampler_want(P.charger != POWER_CHARGER_NONE);
	charge_present(&P.chg, P.charger, power_charge_supported());
	P.next_charge = now + CHARGE_TICK_MS;
	P.charge_ret = power_charge_request(0, NULL);
	if (unlink(OFFLINE_REQUEST) == 0) {
		if (!charging())
			power_off();
		offline = true;
	}
	bool restarted = unlink(POWERD_RESTART_MARK) == 0;
	P.start = (uint8_t)policy_start_reason(reason, offline, restarted);
	if (restarted)
		say("restarted, not started by %s", power_start_name(reason));
	sample(now);
	platform_log_dir();

	/* Use the same snapshot as charger_changed(). If unplugged since that
	   snapshot, catch it here rather than showing the charge screen first. */
	bool present = P.charger != POWER_CHARGER_NONE && charging();
	int start_mv = P.bat.raw_mv;
	int min_mv =
	        policy_start_min((enum power_start)P.start, prof.start_min_mv, (int)P.cutoffs.idle);
	if (P.start != POWER_START_CHARGER &&
	        policy_start_mode((enum power_start)P.start, present, start_mv, min_mv) < 0) {
		/* Too low for a start on one reading: the stock decides on the AMC cycle's mean
		   (GetAkku(0, 3), charging.md fact 23), so a bad first reading isn't a switch-off. */
		while (P.gauge.n < GAUGE_WINDOW) {
			usleep(START_CONFIRM_MS * 1000u);
			sample(now_ms());
		}
		start_mv = P.gauge.median;
		say("low at start, median=%d", start_mv);
	}
	int mode = policy_start_mode((enum power_start)P.start, present, start_mv, min_mv);
	say("start mode=%s reason=%s mv=%d", mode_name(mode),
	        power_start_name((enum power_start)P.start), start_mv);
	if (charging()) {
		/* Why the last session ended, as the PMIC recorded it (doc/hw/pmic.md facts 6, 20). */
		const struct pmic_boot *pb = pmic_boot_info();
		const char *off =
		        pb->turnoff_read ? pmic_turnoff_name(pmic_turnoff_decode(pb->turnoff)) : NULL;
		charge_log("boot turnoff=0x%02x %s irq=0x%02x,0x%02x", pb->turnoff,
		        pb->turnoff_read ? (off ? off : "?") : "unread", pb->irq[0], pb->irq[1]);
	}
	if (charging())
		charge_log("start mode=%s reason=%s mv=%d", mode_name(mode),
		        power_start_name((enum power_start)P.start), start_mv);
	if (mode == POWERD_MODE_CHARGE)
		power_charge_only();
	P.next_log = now;
	if (mode < 0)
		powerd_shutdown(
		        P.start == POWER_START_CHARGER ? "charger-removed" : "battery-low-at-start");
	P.mode = (uint8_t)mode;
	P.pol.charge_mode = mode != POWERD_MODE_NORMAL;

	ret = powerd_thread("battery", POWERD_PRIORITY, SAMPLER_STACK, sampler);
	if (ret != 0)
		say("sampler thread failed %d", -ret);
	ret = powerd_thread("powerd", POWERD_PRIORITY, STACK_SIZE, thread);
	if (ret != 0) {
		say("thread failed %d", -ret);
		return -ret;
	}
	return mode;
}

void powerd_wait_sound(void) {
	pthread_mutex_lock(&P.lock);
	while (P.mode == POWERD_MODE_CHARGE)
		pthread_cond_wait(&P.mode_cv, &P.lock);
	pthread_mutex_unlock(&P.lock);
}

void powerd_wait_normal(void) {
	pthread_mutex_lock(&P.lock);
	while (P.mode != POWERD_MODE_NORMAL)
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

/* Everything but the last step of a switch-off or a restart: the UI told, audio stopped, sync.
   off_limit.h bounds all of it and gives the heartbeats. */
static void wind_down(const char *reason, bool restart) {
	pthread_mutex_lock(&shutdown_lock); /* never unlocked: one switch-off */
	off_limit_start(OFF_LIMIT_MS, restart ? power_restart : power_off);
	power_charge_end(); /* no charge checks from here on */
	vibration_shutdown();
	struct powerd_shutdown s = {.restart = restart};
	snprintf(s.reason, sizeof(s.reason), "%s", reason);
	say("%s %s", restart ? "restart" : "shutdown", reason);
	charge_log("%s %s", restart ? "restart" : "shutdown", reason);
	publish(POWERD_EVT_SHUTDOWN, &s, sizeof(s));
	uint32_t told = now_ms();
	watchdog_beat(P.wdt);
#ifdef FW89_TELEPHONY
	/* Before all that takes time or writes: the transmitter is the battery's heaviest load. */
	if ((!restart || !strcmp(reason, "update")) && telephony_radio_on()) {
		int ret = telephony_radio_off(policy_detach_ms(&P.bat));
		say("radio off %d in %u ms", ret, (unsigned int)(now_ms() - told));
	}
#endif
	watchdog_beat(P.wdt);
	bluetooth_shutdown();
	watchdog_beat(P.wdt);
	uint32_t shown = now_ms() - told;
	if (P.bus && strcmp(reason, "request") != 0 && shown < SHUTDOWN_UI_MS)
		usleep((SHUTDOWN_UI_MS - shown) * 1000u);
	if (P.bus) {
		/* Before the sync: a recording is saved first. */
		struct audiod_msg stop = {.u.value = AUDIOD_STOP_ALL};
		struct bus_msg reply;
		bus_call(P.bus, BUS_EP_AUDIOD, AUDIOD_REQ_STOP, &stop, sizeof(stop), &reply, STOP_TIMEOUT);
	}
	watchdog_beat(P.wdt);
#ifndef FW89_RAMBOOT
	/* What a PC wrote can still be in RAM: up to 2 MB, at 25 KB/s or more. */
	for (unsigned i = 0; !storaged_usb_finish() && i < USB_SAVE_MS / 100; i++) {
		usleep(100000);
		off_limit_extend();
	}
#endif
	off_limit_extend();
	say("sync");
	/* At powerd's priority on purpose: the phone is going off, nothing must hold up the sync. */
	if (P.bus && powerd_music_save(P.bus, MUSIC_SAVE_MS) < 0)
		say("music queue not saved yet, going on");
	save_gauge();
#ifdef FW89_TELEPHONY
	telephony_channels_keep();
#endif
	if (powerd_io_flush(IO_FLUSH_MS) < 0)
		say("charge log and settings not all written");
	watchdog_beat(P.wdt);
	platform_log_flush();
	if (restart) {
		int ret = powerd_leave_mark(POWERD_RESTART_MARK);
		if (ret < 0)
			say("restart mark failed %d", ret);
	}
	watchdog_beat(P.wdt);
	sync();
	watchdog_beat(P.wdt);
#ifdef FW89_DEBUG
	stack_report(restart);
#endif
}

void powerd_shutdown(const char *reason) {
	wind_down(reason, false);
	if (!strcmp(reason, "request") && P.mode == POWERD_MODE_NORMAL &&
	        P.chg.state != POWERD_CHARGE_FAULT && charging()) {
		int ret = powerd_leave_mark(OFFLINE_REQUEST);
		if (ret == 0) {
			sync();
			off_limit_last();
			power_restart();
		}
		say("charge-only request failed %d", ret);
	}
	off_limit_last();
#ifdef FW89_DEBUG
	if (strcmp(reason, "request") == 0)
		power_off_with_console_drain();
#endif
	power_off();
}

void powerd_restart(const char *reason) {
	wind_down(reason, true);
	off_limit_last();
	power_restart();
}
