/* SPDX-License-Identifier: MIT */
#include <string.h>

#include "cpu_policy.h"

void cpu_policy_init(struct cpu_policy *p, uint64_t now_us) {
	for (int i = 0; i < CPU_CLIENTS; i++)
		p->request[i] = CPU_LEVEL_6M5;
	p->on = true;
	cpu_policy_reset(p, now_us);
}

bool cpu_policy_request(struct cpu_policy *p, enum cpu_client client, enum cpu_level min) {
	if ((unsigned)client >= CPU_CLIENTS || (unsigned)min >= CPU_LEVELS)
		return false;
	p->request[client] = (uint8_t)min;
	return true;
}

enum cpu_level cpu_policy_level(const struct cpu_policy *p) {
	enum cpu_level level = CPU_LEVEL_6M5;

	if (!p->on)
		return CPU_LEVEL_208M;
	for (int i = 0; i < CPU_CLIENTS; i++)
		if (p->request[i] > level)
			level = (enum cpu_level)p->request[i];
	return level;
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
	if (used != CPU_LEVEL_208M)
		p->stats.switches++;
}

void cpu_policy_reset(struct cpu_policy *p, uint64_t now_us) {
	memset(&p->stats, 0, sizeof(p->stats));
	p->stats.since_us = now_us;
}

const char *cpu_level_name(enum cpu_level level) {
	static const char *const names[CPU_LEVELS] = {"6.5", "52", "104", "208"};

	return (unsigned)level < CPU_LEVELS ? names[level] : "?";
}

const char *cpu_client_name(enum cpu_client client) {
	static const char *const names[CPU_CLIENTS] = {"audio", "l1", "java"};

	return (unsigned)client < CPU_CLIENTS ? names[client] : "?";
}
