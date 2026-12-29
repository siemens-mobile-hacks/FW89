/* SPDX-License-Identifier: MIT */
#include <stddef.h>

#include "cpu_policy.h"

static void update(struct cpu_policy *p) {
	uint8_t level = CPU_LEVEL_6M5;

	for (int i = 0; i < CPU_CLIENTS; i++) {
#ifdef CPU_SGOLD_DIVIDER
		/* The radio needs the running clock only: the stocks wait at 26 MHz in a call too. */
		if (i == CPU_CLIENT_RADIO)
			continue;
#endif
		if (p->request[i] > level)
			level = p->request[i];
	}
	p->run = p->max;
#ifdef CPU_SGOLD_DIVIDER
	if (p->dark && p->run > CPU_LEVEL_104M && level <= CPU_LEVEL_104M)
		p->run = CPU_LEVEL_104M;
#endif
	if (p->request[CPU_CLIENT_SIM] > p->run)
		p->run = p->request[CPU_CLIENT_SIM];
	if (p->request[CPU_CLIENT_RADIO] > p->run)
		p->run = p->request[CPU_CLIENT_RADIO];
	if (!p->on || level > p->run)
		level = p->run;
	p->level = level;
}

void cpu_policy_init(struct cpu_policy *p, uint64_t now_us) {
	for (int i = 0; i < CPU_CLIENTS; i++)
		p->request[i] = CPU_LEVEL_6M5;
	p->on = true;
	p->max = CPU_LEVEL_208M;
	update(p);
	cpu_policy_reset(p, now_us);
}

bool cpu_policy_request(struct cpu_policy *p, enum cpu_client client, enum cpu_level min) {
	if ((unsigned)client >= CPU_CLIENTS || (unsigned)min >= CPU_LEVELS)
		return false;
	p->request[client] = (uint8_t)min;
	update(p);
	return true;
}

void cpu_policy_set_on(struct cpu_policy *p, bool on) {
	p->on = on;
	update(p);
}

void cpu_policy_set_dark(struct cpu_policy *p, bool dark) {
	p->dark = dark;
	update(p);
}

bool cpu_policy_set_max(struct cpu_policy *p, enum cpu_level max) {
#ifdef CPU_SGOLD_DIVIDER
	if ((unsigned)max >= CPU_LEVELS)
		return false;
#else
	if (max != CPU_LEVEL_52M && max != CPU_LEVEL_104M && max != CPU_LEVEL_208M)
		return false;
#endif
	p->max = (uint8_t)max;
	update(p);
	return true;
}

enum cpu_level cpu_policy_level(const struct cpu_policy *p) {
	return (enum cpu_level)p->level;
}

enum cpu_level cpu_policy_run(const struct cpu_policy *p) {
	return (enum cpu_level)p->run;
}

void cpu_policy_account(struct cpu_policy *p, enum cpu_level used, uint32_t down_us,
        uint32_t wait_us, uint32_t up_us) {
	if ((unsigned)used >= CPU_LEVELS)
		used = CPU_LEVEL_208M;
	struct cpu_level_stats *s = &p->stats.level[used];

	s->wait_us += wait_us;
	s->waits++;
	if (down_us > s->worst_down_us)
		s->worst_down_us = down_us;
	if (up_us > s->worst_up_us)
		s->worst_up_us = up_us;
	if (used != p->run)
		p->stats.switches++;
}

void cpu_policy_reset(struct cpu_policy *p, uint64_t now_us) {
	/* By hand: os/bare, which links SieGSM's platform/sim with this, has no libc. */
	unsigned char *b = (unsigned char *)&p->stats;
	for (size_t i = 0; i < sizeof(p->stats); i++)
		b[i] = 0;
	p->stats.since_us = now_us;
}

/* The levels' nominal clocks (hal_clock_level_hz() with FW89's PLL), without reading the CGU. */
#if defined(CPU_SGOLD_DIVIDER) || defined(FW89_S66_RAM_104)
static const uint32_t level_khz[CPU_LEVELS] = {26000, 52000, 104000, 208000};
#else
static const uint32_t level_khz[CPU_LEVELS] = {6500, 52000, 104000, 208000};
#endif

bool cpu_load(const struct cpu_snapshot *a, const struct cpu_snapshot *b, struct cpu_load *out) {
	if (a->since_us != b->since_us || b->now_us <= a->now_us)
		return false;
	uint64_t elapsed = b->now_us - a->now_us, waiting = 0, khz_us = 0;

	for (int i = 0; i < CPU_LEVELS; i++) {
		if (b->wait_us[i] < a->wait_us[i])
			return false;
		uint64_t w = b->wait_us[i] - a->wait_us[i];

		waiting += w;
		khz_us += w * level_khz[i];
	}
	if (b->sleep_us < a->sleep_us)
		return false;
	waiting += b->sleep_us - a->sleep_us;
	if (waiting > elapsed)
		waiting = elapsed;
	uint64_t running = elapsed - waiting;

	uint32_t run_khz = level_khz[b->max < CPU_LEVELS ? b->max : CPU_LEVEL_208M];

	khz_us += running * run_khz;
	uint64_t khz = (khz_us + elapsed / 2) / elapsed;

	out->khz = (uint32_t)(khz < run_khz ? khz : run_khz);
	out->pct = (uint8_t)((running * 100 + elapsed / 2) / elapsed);
	return true;
}

const char *cpu_level_name(enum cpu_level level) {
#ifdef CPU_LEVEL_26M
	if (level == CPU_LEVEL_26M)
		return "26";
#endif
	static const char *const names[CPU_LEVELS] = {"6.5", "52", "104", "208"};

	return (unsigned)level < CPU_LEVELS ? names[level] : "?";
}

const char *cpu_client_name(enum cpu_client client) {
	static const char *const names[CPU_CLIENTS] = {
	        "audio", "l1", "java", "sim", "radio", "video", "camera", "serial"};

	return (unsigned)client < CPU_CLIENTS ? names[client] : "?";
}
