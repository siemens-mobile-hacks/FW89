/* SPDX-License-Identifier: MIT */
/* The governor on hal/clock (D70). */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <hal/boot.h>
#include <hal/cfi.h>
#include <hal/clock.h>
#include <hal/os.h>
#include <hal/rtc.h>
#include <platform/cpu.h>
#ifdef CPU_SCCU_SLEEP
#include <hal/bluetooth.h>
#include <hal/sccu.h>
#include <hal/stm.h>
#include <hal/tpu.h>
#include <hal/wdt.h>
#include <platform/accessory.h>
#include <platform/console.h>
#include <platform/sleep_time.h>
#ifdef FW89_SGOLD_FULL
#define SLEEP_GUARD 1 /* enum cpu_sleep_stop */
#include <hal/sgold.h>
#include <platform/pmic.h>
#include <platform/rtc.h>
#include <platform/sd.h>
#endif
#endif

#include "cpu_policy.h"

_Static_assert((int)CPU_LEVEL_6M5 == (int)HAL_CLOCK_6M5 && (int)CPU_LEVEL_52M == (int)HAL_CLOCK_52M &&
                (int)CPU_LEVEL_104M == (int)HAL_CLOCK_104M &&
                (int)CPU_LEVEL_208M == (int)HAL_CLOCK_208M && (int)CPU_LEVELS == (int)HAL_CLOCK_LEVELS,
        "platform/cpu.h's levels are hal/clock.h's");

static struct cpu_policy g_policy;
static bool g_ready;

static void ready(void) {
	if (!g_ready) {
		cpu_policy_init(&g_policy, hal_time_us());
#ifdef CPU_SGOLD_DIVIDER
		cpu_policy_set_max(&g_policy, CPU_LEVEL_104M);
#endif
#ifdef CPU_SCCU_SLEEP
		hal_sccu_lock_watch();
#endif
		g_ready = true;
	}
}

#ifdef CPU_SCCU_SLEEP
static struct {
	uint32_t (*frames)(void);
	void (*slept)(uint32_t frames);
	bool set_up, radio, timer, power_ready;
	int temperature, ref_temperature;
	uint64_t measured_us, synced_us;
	uint32_t refout;
	bool sync_due;
	enum { REF_NONE, REF_RUNNING, REF_VALID } ref;
	uint8_t awake; /* enum cpu_awake: why sleep_idle() last refused */
	struct cpu_sleep_stats stats;
} g_sleep;

static void timer_stop(void) {
	if (g_sleep.timer) {
		hal_tpu_irq_enable(false);
		hal_tpu_stop();
		g_sleep.timer = false;
	}
}

void cpu_sleep_radio(bool active) {
	hal_irqstate_t state = hal_irq_save();

	if (active)
		timer_stop();
	g_sleep.radio = active;
	hal_irq_restore(state);
}

void cpu_sleep_temperature(int dk) {
	hal_irqstate_t state = hal_irq_save();

	g_sleep.power_ready = true;
	if (dk > 0)
		g_sleep.temperature = dk;
	hal_irq_restore(state);
}

/* hal_tpu's dispatcher acknowledges INT0. No frame program or mid-frame work. */
static void timer_frame(int irq, void *arg) {
	(void)irq;
	(void)arg;
}

static bool timer_start(void) {
	if (g_sleep.timer)
		return true;
	hal_tpu_init(HAL_TPU_FRAME_TICKS);
	hal_tpu_publish(0, NULL, 0, 0);
	if (hal_tpu_irq_attach(timer_frame, NULL, 8) < 0) {
		hal_tpu_stop();
		return false;
	}
	hal_tpu_irq_enable(true);
	hal_tpu_start();
	g_sleep.timer = true;
	return true;
}

void cpu_sleep_client(uint32_t (*frames)(void), void (*slept)(uint32_t frames)) {
	hal_irqstate_t state = hal_irq_save();

	g_sleep.frames = frames && slept ? frames : NULL;
	g_sleep.slept = slept;
	hal_irq_restore(state);
}

void cpu_sleep_veto(enum cpu_sleep_veto veto, bool on) {
	hal_irqstate_t state = hal_irq_save();

	if (on)
		g_sleep.stats.vetoes |= 1u << veto;
	else
		g_sleep.stats.vetoes &= ~(1u << veto);
	hal_irq_restore(state);
}

void cpu_sleep_stats(struct cpu_sleep_stats *out) {
	hal_irqstate_t state = hal_irq_save();

	*out = g_sleep.stats;
	out->client = g_sleep.frames != NULL;
	out->timer = g_sleep.timer;
	out->ref_valid = g_sleep.ref == REF_VALID;
	hal_irq_restore(state);
}

static void sleep_stats_reset(void) {
	uint8_t vetoes = g_sleep.stats.vetoes, stop = g_sleep.stats.stop;

	g_sleep.stats = (struct cpu_sleep_stats){.vetoes = vetoes, .stop = stop};
}

const char *cpu_sleep_busy_name(enum cpu_sleep_busy busy) {
	static const char *const names[CPU_SLEEP_BUSY_COUNT] = {
	        "dsp", "charge", "208mhz", "flash", "card", "motor", "keys"};

	return busy < CPU_SLEEP_BUSY_COUNT ? names[busy] : "?";
}

const char *cpu_sleep_order(void) {
	return hal_sccu_routine();
}

#ifdef SLEEP_GUARD
_Static_assert(HAL_SCCU_BUSY_DSP == 1u << CPU_SLEEP_BUSY_DSP && HAL_SCCU_BUSY_CHARGE == 1u << CPU_SLEEP_BUSY_CHARGE &&
                       HAL_SCCU_BUSY_FAST == 1u << CPU_SLEEP_BUSY_FAST,
        "hal/sccu.h's bits");

static uint32_t busy(void) {
	uint32_t b = hal_sccu_busy();

	b |= (hal_cfi_busy() ? 1u << CPU_SLEEP_BUSY_FLASH : 0) | (sd_busy() ? 1u << CPU_SLEEP_BUSY_CARD : 0) |
	     (hal_sgold_motor_on() ? 1u << CPU_SLEEP_BUSY_MOTOR : 0) |
	     (hal_sgold_keypad_lit() ? 1u << CPU_SLEEP_BUSY_KEYS : 0);
	for (unsigned int i = 0; i < CPU_SLEEP_BUSY_COUNT; i++)
		g_sleep.stats.short_busy[i] += b >> i & 1u;
	return b;
}

/* Awake for the way in, the pre-wake-up's two frames and the rest of the frame a key cut into. */
#define AWAKE_MAX_US 30000u

/* The part of the sleep that the CPU was awake, whether the STM stops with the oscillator or not
   (clocks.md fact 44). */
static uint32_t awake_us(const struct hal_sccu_sleep *r) {
	uint32_t apart = r->real_us > r->stm_us ? r->real_us - r->stm_us : r->stm_us - r->real_us;

	return apart < r->stm_us ? apart : r->stm_us;
}

/* frames: what the sleep was asked for, its consumed frame included. After the OS's time is right again. */
static void judge(const struct hal_sccu_sleep *r, uint32_t frames, uint32_t number) {
	const uint32_t awake = awake_us(r);

	if (awake > g_sleep.stats.worst_awake_us)
		g_sleep.stats.worst_awake_us = awake;
	if (number == 1)
		hal_log(HAL_LOG_INFO, "sleep: first deep sleep, order %s, %lu of %lu frames, awake %lu us",
		        hal_sccu_routine(), (unsigned long)r->frames, (unsigned long)frames, (unsigned long)awake);
	const bool late = awake > AWAKE_MAX_US || r->frames > frames + 1u;
	if (r->end != HAL_SCCU_ABANDONED && !late)
		return;
	if (late) {
		g_sleep.stats.late++;
		g_sleep.stats.stop = CPU_SLEEP_STOP_LATE;
	}
	hal_log(HAL_LOG_ERR, "sleep: order %s, deep sleep %lu went wrong: %s, %lu of %lu frames, awake %lu us%s",
	        hal_sccu_routine(), (unsigned long)number,
	        r->end == HAL_SCCU_ABANDONED ? "the CPU's clock did not stop" : "it woke late",
	        (unsigned long)r->frames, (unsigned long)frames, (unsigned long)awake,
	        late ? ", no more until the next start" : "");
}

void cpu_sleep_forbid(void) {
	g_sleep.stats.stop = CPU_SLEEP_STOP_HANGS;
}

bool cpu_sleep_hung(void) {
	const uint32_t mark = rtc_last_mark(), was = mark >> 21 & 7u;
	const struct pmic_boot *b = pmic_boot_info();

	if (mark >> 24 != HAL_RTC_MARK_ID || (was != HAL_RTC_MARK_ASLEEP && was != HAL_RTC_MARK_ASLEEP_OFF))
		return false;
	if (mark >> HAL_RTC_MARK_STEP_SHIFT & 0xFu)
		return true;
	return b->turnoff_read && (pmic_turnoff_decode(b->turnoff) == PMIC_TURNOFF_WATCHDOG_MIN ||
	                                  pmic_turnoff_decode(b->turnoff) == PMIC_TURNOFF_WATCHDOG_MAX);
}
#endif

static bool sleep_set_up(void) {
#ifdef SLEEP_GUARD
	if (cpu_sleep_hung())
		g_sleep.stats.stop = CPU_SLEEP_STOP_HUNG;
	else if (!hal_sccu_init())
		g_sleep.stats.stop = CPU_SLEEP_STOP_ROUTINE;
	if (g_sleep.stats.stop)
		hal_log(HAL_LOG_ERR, "sleep: order %s, no deep sleep until the next start: %s", hal_sccu_routine(),
		        g_sleep.stats.stop == CPU_SLEEP_STOP_HUNG ? "the last one did not end" : "no routine in the ITCM");
	return !g_sleep.stats.stop;
#else
	return hal_sccu_init();
#endif
}

/* The frames a time leaves: the wait for the frame interrupt (up to one) and the rounding of the
   wake (one) come off. */
static uint32_t frames_in(uint32_t us) {
	uint32_t f = (uint32_t)((uint64_t)us * 1000u / HAL_SCCU_FRAME_NS);

	return f > 2 ? f - 2 : 0;
}

/* Fact 41. Never interrupt a running measurement to refresh it. */
static bool ref_ready(void) {
	if (g_sleep.ref == REF_VALID) {
		int delta = g_sleep.temperature - g_sleep.ref_temperature;
		if (!sleep_ref_due(hal_stm_us64() - g_sleep.measured_us, delta))
			return true;
		g_sleep.ref = REF_NONE;
	}
	if (g_sleep.ref == REF_NONE) {
		g_sleep.ref_temperature = g_sleep.temperature;
		hal_sccu_ref_start();
		g_sleep.stats.refs++;
		g_sleep.ref = REF_RUNNING;
		return false;
	}
	switch (hal_sccu_ref_state()) {
		case HAL_SCCU_REF_VALID:
			g_sleep.ref = REF_VALID;
			g_sleep.measured_us = hal_stm_us64();
			g_sleep.refout = hal_sccu_ref_out();
			g_sleep.sync_due = true;
			return true;
		case HAL_SCCU_REF_FAILED:
			g_sleep.stats.ref_failed++;
			g_sleep.ref = REF_NONE;
			return false;
		default:
			return false;
	}
}

/* The OS timer that refused or shortened a sleep, counted by owner; a new one takes the least
   counted place. */
static void count_os_limit(void) {
	char who[sizeof(g_sleep.stats.os_limit[0].who)];
	unsigned int least = 0;

	hal_os_sleep_limit(who, sizeof(who));
	for (unsigned int i = 0; i < sizeof(g_sleep.stats.os_limit) / sizeof(g_sleep.stats.os_limit[0]); i++) {
		if (strcmp(g_sleep.stats.os_limit[i].who, who) == 0) {
			g_sleep.stats.os_limit[i].n++;
			return;
		}
		if (g_sleep.stats.os_limit[i].n < g_sleep.stats.os_limit[least].n)
			least = i;
	}
	strcpy(g_sleep.stats.os_limit[least].who, who);
	g_sleep.stats.os_limit[least].n = 1;
}

static bool stay_awake(unsigned int why) {
	g_sleep.awake = (uint8_t)why;
	return false;
}

/* With IRQ masked. False when no sleep was tried: the caller waits as before. */
static bool sleep_idle(void) {
	bool off = !g_sleep.radio && g_sleep.power_ready;
	if ((g_sleep.stats.vetoes & ((1u << CPU_SLEEP_VETO_USER) | (1u << CPU_SLEEP_VETO_USB))) ||
	        !g_policy.on || g_sleep.stats.stop) {
		timer_stop();
		return stay_awake(g_sleep.stats.vetoes & 1u << CPU_SLEEP_VETO_USB ? CPU_AWAKE_USB : CPU_AWAKE_OTHER);
	}
	if ((!off && !g_sleep.frames) || g_policy.request[CPU_CLIENT_L1] != CPU_LEVEL_6M5)
		return stay_awake(CPU_AWAKE_RADIO);
	if (cpu_policy_level(&g_policy) != CPU_LEVEL_6M5)
		return stay_awake(CPU_AWAKE_CLIENT);
	/* No paging deadline. The OS and the watchdog can only shorten this budget. */
	uint32_t n = off ? 476u : g_sleep.frames();
	if (n <= HAL_SCCU_MIN_FRAMES)
		return stay_awake(CPU_AWAKE_RADIO);
	if (accessory_uart_peer()) {
		timer_stop();
		g_sleep.stats.vetoes |= 1u << CPU_SLEEP_VETO_CABLE;
		return stay_awake(CPU_AWAKE_CABLE);
	}
	g_sleep.stats.vetoes &= ~(1u << CPU_SLEEP_VETO_CABLE);
#ifdef SLEEP_GUARD
	const uint32_t held = busy();
	if (held) {
		timer_stop();
		return stay_awake(CPU_AWAKE_BUSY + (unsigned int)__builtin_ctz(held));
	}
#endif
	/* The sleep stops the UART's clock: it would cut a character being sent and lose the next. */
	if (platform_console_busy()) {
		g_sleep.stats.short_uart++;
		return stay_awake(CPU_AWAKE_UART);
	}
	if (off && !timer_start())
		return stay_awake(CPU_AWAKE_OTHER);
	if (!g_sleep.set_up) {
		g_sleep.set_up = true;
		if (!sleep_set_up())
			return stay_awake(CPU_AWAKE_OTHER);
	}
	if (!ref_ready())
		return stay_awake(CPU_AWAKE_OTHER);
	uint32_t os = frames_in(hal_os_sleep_budget_us());
	uint32_t wdt = frames_in(hal_pmic_wdt_sleep_us());
	if (n > os) {
		n = os;
		count_os_limit();
		if (os > HAL_SCCU_MIN_FRAMES)
			g_sleep.stats.limited_os++;
	}
	if (n > wdt)
		n = wdt;
	if (n <= HAL_SCCU_MIN_FRAMES) {
		if (os <= HAL_SCCU_MIN_FRAMES)
			g_sleep.stats.short_os++;
		else
			g_sleep.stats.short_wdt++;
		return stay_awake(os <= HAL_SCCU_MIN_FRAMES ? CPU_AWAKE_OS : CPU_AWAKE_WDT);
	}
	if (n > HAL_SCCU_MAX_FRAMES + 1u)
		n = HAL_SCCU_MAX_FRAMES + 1u;

	if (!hal_bt_sleep_enter()) {
		g_sleep.stats.short_bt++;
		return stay_awake(CPU_AWAKE_BT);
	}
	struct hal_sccu_sleep r;
	const uint32_t number = g_sleep.stats.sleeps + g_sleep.stats.early + g_sleep.stats.abandoned + 1u;
	hal_os_sleep_enter();
	hal_rtc_mark_set(HAL_RTC_MARK(off ? HAL_RTC_MARK_ASLEEP_OFF : HAL_RTC_MARK_ASLEEP, n - 1u, number));
	hal_sccu_sleep(n - 1u, &r);
	hal_rtc_mark_set(HAL_RTC_MARK(HAL_RTC_MARK_WOKEN, 0, number));
	hal_bt_sleep_exit();
	if (r.end == HAL_SCCU_NOT_ALIGNED) {
		g_sleep.stats.missed++;
	} else if (r.end == HAL_SCCU_DMA) {
		g_sleep.stats.dma++;
	} else {
		if (r.real_us > r.stm_us) {
			hal_stm_add_us(r.real_us - r.stm_us);
			g_sleep.stats.stm_lost_us += r.real_us - r.stm_us;
		}
		if (!off)
			g_sleep.slept(r.frames);
		if (r.real_us >= 1000000u)
			g_sleep.sync_due = true;
		g_sleep.stats.slept_us += r.real_us;
		g_sleep.stats.frames += r.frames;
		if (r.frames > g_sleep.stats.longest)
			g_sleep.stats.longest = r.frames;
		if (r.end == HAL_SCCU_FULL)
			g_sleep.stats.sleeps++;
		else if (r.end == HAL_SCCU_EARLY)
			g_sleep.stats.early++;
		else
			g_sleep.stats.abandoned++;
	}
	hal_os_sleep_exit();
#ifdef SLEEP_GUARD
	if (r.end != HAL_SCCU_NOT_ALIGNED && r.end != HAL_SCCU_DMA)
		judge(&r, n, number);
#endif
	return true;
}
#endif

/* The running clock and the waits' level, to log what a change moved. */
struct clocks {
	uint8_t run, level;
};

static struct clocks clocks_now(void) {
	return (struct clocks){cpu_policy_run(&g_policy), cpu_policy_level(&g_policy)};
}

/* The last failed switch's hal_clock_run_fault(), until log_change() reports it. */
static uint32_t g_fault;

/* With IRQ masked: switches the running clock when a change of the policy moved it. A switch that
   fails (on the S65/S66 only 208 MHz can, hal/clock.h) leaves the clock where it was, and the cap
   comes down to 104 MHz. False then. */
static bool apply(struct clocks was) {
	enum cpu_level run = cpu_policy_run(&g_policy);

	if (run == was.run || hal_clock_run((enum hal_clock_level)run))
		return true;
	g_fault = hal_clock_run_fault();
	cpu_policy_set_max(&g_policy, CPU_LEVEL_104M);
	run = cpu_policy_run(&g_policy);
	if (run != was.run)
		hal_clock_run((enum hal_clock_level)run);
	return false;
}

#ifdef CPU_SGOLD_DIVIDER
static void log_bus(const char *what, const struct hal_clock_bus *b) {
	/* One line within hal_log's 160 characters: EBU_CON, BFCON, BUSCON0, SDRMOD0/1, SDRMCON0/1,
	   CGU_CON0/1/2, CGU_OSC, SCU_EBUCLC1/2. */
	hal_log(HAL_LOG_INFO,
	        "cpu: %s ebu %lx %lx %lx mod %lx/%lx con %lx/%lx cgu %lx/%lx/%lx/%lx clc %lx/%lx", what,
	        (unsigned long)b->ebu_con, (unsigned long)b->bfcon, (unsigned long)b->buscon0,
	        (unsigned long)b->sdrmod[0], (unsigned long)b->sdrmod[1], (unsigned long)b->sdrmcon[0],
	        (unsigned long)b->sdrmcon[1], (unsigned long)b->con0, (unsigned long)b->con1,
	        (unsigned long)b->con2, (unsigned long)b->osc, (unsigned long)b->ebuclc1,
	        (unsigned long)b->ebuclc2);
}

/* The EBU profile the switch ended on, the faults of the ones tried before it and the first NOR
   word that read back different, if one did. */
static void log_profile(const struct hal_clock_bus *b) {
	hal_log(HAL_LOG_INFO, "cpu: 208 MHz ebu profile %u tried %08lx nor %08lx want %08lx got %08lx",
	        b->profile, (unsigned long)b->tried, (unsigned long)b->nor[b->profile].addr,
	        (unsigned long)b->nor[b->profile].want, (unsigned long)b->nor[b->profile].got);
	for (unsigned p = 0; p < b->profile; p++)
		if (b->nor[p].addr)
			hal_log(HAL_LOG_INFO, "cpu: profile %u nor %08lx want %08lx got %08lx", p,
			        (unsigned long)b->nor[p].addr, (unsigned long)b->nor[p].want,
			        (unsigned long)b->nor[p].got);
}

/* The faults by name, as hal/clock.h lists them. */
static void log_fault(uint32_t fault) {
	static const char *const names[] = {
	        "cgu", "ebu", "flash", "sdram-word", "sdram-line", "guard", "before", "back"};
	char text[96] = "";
	size_t len = 0;
	for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++)
		if (fault & (1u << i))
			len += (size_t)snprintf(text + len, sizeof(text) - len, " %s", names[i]);
	struct hal_clock_bus at;
	hal_clock_run_bus(NULL, &at);
	hal_log(HAL_LOG_ERR, "cpu: 208 MHz failed (%02lx:%s), cap 104 MHz", (unsigned long)fault, text);
	log_bus("at the switch", &at);
	log_profile(&at);
}
#endif

/* With IRQ enabled: one line for the first call, each change of the running clock or the
   waits' level, and each cap set (always: on SGOLD2 the saved 208 MHz is the default cap, which
   moves nothing). */
static void log_change(struct clocks was, const char *by, bool always) {
	static bool logged;
	struct clocks now = clocks_now();

#ifdef CPU_SGOLD_DIVIDER
	if (g_fault) {
		log_fault(g_fault);
		g_fault = 0;
	}
#endif

	if (logged && !always && now.run == was.run && now.level == was.level)
		return;
	struct cpu_clocks c;
	cpu_clocks(&c);
	char measured[24] = "";
	/* A new running clock is timed as at boot ("cpu: ... MHz measured"): the STM against a loop
	   of known cycles. */
	if (!logged || now.run != was.run) {
		uint32_t khz = hal_clock_measure_cpu_khz();
		snprintf(measured, sizeof(measured), " measured=%lu.%lu", (unsigned long)(khz / 1000),
		        (unsigned long)(khz % 1000 / 100));
	}
	logged = true;
	hal_log(HAL_LOG_INFO, "cpu: run=%s idle=%s cap=%s by=%s cpu_mhz=%lu%s",
	        cpu_level_name((enum cpu_level)now.run), cpu_level_name((enum cpu_level)now.level),
	        cpu_level_name((enum cpu_level)g_policy.max), by,
	        (unsigned long)((c.cpu_hz + 500000) / 1000000), measured);
}

void cpu_request(enum cpu_client client, enum cpu_level min) {
	hal_irqstate_t state = hal_irq_save();

	ready();
	struct clocks was = clocks_now();
	cpu_policy_request(&g_policy, client, min);
	apply(was);
	hal_irq_restore(state);
	/* The SIM and layer 1 ask for their waits' level and give it up at every exchange and every
	   scanned channel: only a new running clock is worth a line then. */
	if ((client != CPU_CLIENT_SIM && client != CPU_CLIENT_L1) || g_fault || clocks_now().run != was.run)
		log_change(was, cpu_client_name(client), false);
}

void cpu_governor_set(bool on) {
	hal_irqstate_t state = hal_irq_save();

	ready();
	struct clocks was = clocks_now();
	cpu_policy_set_on(&g_policy, on);
	hal_irq_restore(state);
	log_change(was, on ? "governor-on" : "governor-off", false);
}

bool cpu_governor_on(void) {
	return !g_ready || g_policy.on;
}

int cpu_max_set(enum cpu_level max) {
#ifdef CPU_SGOLD_DIVIDER
	/* The bus as it is before 208 MHz, on the UART before the switch: if the phone stops in it,
	   this is the log's last line. */
	if (max == CPU_LEVEL_208M && (!g_ready || cpu_policy_run(&g_policy) != CPU_LEVEL_208M)) {
		struct hal_clock_bus now;
		hal_clock_run_bus(&now, NULL);
		log_bus("to 208 MHz from", &now);
		hal_msleep(50);
	}
#endif
	hal_irqstate_t state = hal_irq_save();

	ready();
	struct clocks was = clocks_now();
	bool ok = cpu_policy_set_max(&g_policy, max);
	bool ran = ok && apply(was);
	hal_irq_restore(state);
	if (ok)
		log_change(was, "cap", true);
#ifdef CPU_SGOLD_DIVIDER
	if (ran && cpu_policy_run(&g_policy) == CPU_LEVEL_208M && was.run != CPU_LEVEL_208M) {
		struct hal_clock_bus at;
		hal_clock_run_bus(NULL, &at);
		log_bus("208 MHz checked, at switch", &at);
		log_profile(&at);
	}
#endif
	return !ok ? -EINVAL : ran ? 0 : -EIO;
}

#ifdef CPU_SGOLD_DIVIDER
void cpu_screen_dark(bool dark) {
	hal_irqstate_t state = hal_irq_save();

	ready();
	struct clocks was = clocks_now();
	cpu_policy_set_dark(&g_policy, dark);
	apply(was);
	hal_irq_restore(state);
	log_change(was, dark ? "dark" : "light", false);
}
#endif

enum cpu_level cpu_max(void) {
#ifdef CPU_SGOLD_DIVIDER
	return g_ready ? (enum cpu_level)g_policy.max : CPU_LEVEL_104M;
#else
	return g_ready ? (enum cpu_level)g_policy.max : CPU_LEVEL_208M;
#endif
}

void cpu_stats(struct cpu_stats *out) {
	hal_irqstate_t state = hal_irq_save();

	ready();
	*out = g_policy.stats;
	for (int i = 0; i < CPU_CLIENTS; i++)
		out->request[i] = g_policy.request[i];
	out->on = g_policy.on;
	out->max = g_policy.run;
	out->cap = g_policy.max;
	out->now_us = hal_time_us();
	hal_irq_restore(state);
}

void cpu_stats_snapshot(struct cpu_snapshot *out) {
	hal_irqstate_t state = hal_irq_save();

	ready();
	out->since_us = g_policy.stats.since_us;
	for (int i = 0; i < CPU_LEVELS; i++)
		out->wait_us[i] = g_policy.stats.level[i].wait_us;
#ifdef CPU_SCCU_SLEEP
	out->sleep_us = g_sleep.stats.slept_us;
#else
	out->sleep_us = 0;
#endif
	out->max = g_policy.run;
	out->now_us = hal_time_us();
	hal_irq_restore(state);
}

void cpu_stats_reset(void) {
	hal_irqstate_t state = hal_irq_save();

	ready();
	cpu_policy_reset(&g_policy, hal_time_us());
#ifdef CPU_SCCU_SLEEP
	sleep_stats_reset();
#endif
	hal_irq_restore(state);
}

void cpu_clocks(struct cpu_clocks *out) {
	out->cpu_hz = hal_clock_cpu_hz();
	out->ahb_hz = hal_clock_ahb_hz();
	out->fpi1_hz = hal_clock_fpi1_hz();
	hal_cfi_load_stats(&out->flash_load_us, &out->flash_load_restarts);
#ifdef CPU_SCCU_SLEEP
	out->pll_lost = hal_sccu_lock_lost();
#else
	out->pll_lost = 0;
#endif
}

uint32_t cpu_level_hz(enum cpu_level level) {
	return hal_clock_level_hz((enum hal_clock_level)level);
}

void cpu_idle(void) {
	struct hal_clock_wait w;

	ready();
#ifdef CPU_SCCU_SLEEP
	/* The first idle after wake follows the catch-up tick. */
	if (g_sleep.refout && (g_sleep.sync_due || hal_stm_us64() - g_sleep.synced_us >= 120000000u)) {
		if (hal_os_sleep_sync(g_sleep.refout))
			g_sleep.stats.rtc_syncs++;
		g_sleep.synced_us = hal_stm_us64();
		g_sleep.sync_due = false;
	}
	if (sleep_idle())
		return;
#endif
	hal_clock_wait((enum hal_clock_level)cpu_policy_level(&g_policy), &w);
	cpu_policy_account(&g_policy, (enum cpu_level)w.level, w.down_us, w.wait_us, w.up_us);
#ifdef CPU_SCCU_SLEEP
	g_sleep.stats.awake_us[g_sleep.awake] += w.wait_us;
#endif
}

uint64_t cpu_time_us(void) {
	return hal_time_us();
}
