/* SPDX-License-Identifier: MIT */
#include <unistd.h>

#include "io.h"
#include "sampler.h"

#define SAMPLER_STACK 4096

/* The battery sampler (D107): its own thread on the charging tick while a charger is in. */
static struct {
	pthread_mutex_t lock;
	pthread_cond_t cv;
	bool want;          /* a charger is in */
	uint32_t period_ms; /* the cycle asked for */
	struct amc amc;
	struct amc_health health;
	bool have;     /* amc.last holds a cycle with a battery sample since the charger came */
} A = {.lock = PTHREAD_MUTEX_INITIALIZER,
        .cv = PTHREAD_COND_INITIALIZER,
        .health = {.q = CHARGE_Q_MAX, .period_ms = AMC_FAST_MS},
        .period_ms = AMC_FAST_MS};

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
		amc_init(&A.amc, A.period_ms, powerd_now_ms());
		amc_health_init(&A.health, A.period_ms, powerd_now_ms());
		A.have = false;
		pthread_mutex_unlock(&A.lock);
		int ret = power_tick_start();
		if (ret < 0) {
			if (!said)
				sampler_failed(ret);
			said = true;
			usleep(CHARGE_TICK_MS * 1000u);
			continue;
		}
		bool on = false;
		power_tick_sampling(mask, AMC_LAP, false);
		for (;;) {
			power_tick_wait(on ? 50 : 20);
			uint32_t now = powerd_now_ms();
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

void sampler_want(bool want) {
	pthread_mutex_lock(&A.lock);
	if (want && !A.want) { /* the last charger's readings don't count, whatever the thread does */
		amc_health_init(&A.health, A.period_ms, powerd_now_ms());
		A.have = false;
	}
	A.want = want;
	pthread_cond_broadcast(&A.cv);
	pthread_mutex_unlock(&A.lock);
}

int sampler_start(void) {
	return powerd_thread("battery", POWERD_PRIORITY, SAMPLER_STACK, sampler);
}

void sampler_period(uint32_t ms) {
	pthread_mutex_lock(&A.lock);
	A.period_ms = ms;
	pthread_mutex_unlock(&A.lock);
}

void sampler_read(struct charge_in *in, uint32_t now) {
	pthread_mutex_lock(&A.lock);
	in->q = amc_health(&A.health, A.period_ms, now);
	in->cycles = A.health.cycles;
	in->cycle = A.amc.last;
	in->cycle.high = amc_take_high(&A.amc);
	if (!A.have)
		in->cycle.low = in->cycle.high = -1;
	pthread_mutex_unlock(&A.lock);
}

bool sampler_low(int *mv) {
	pthread_mutex_lock(&A.lock);
	bool have = A.have;
	if (have)
		*mv = A.amc.last.low;
	pthread_mutex_unlock(&A.lock);
	return have;
}

bool sampler_early(const struct charge *charge, bool radio) {
	pthread_mutex_lock(&A.lock);
	bool early = A.have && charge_early(charge, &A.amc.last, radio);
	pthread_mutex_unlock(&A.lock);
	return early;
}

unsigned sampler_quality(void) {
	pthread_mutex_lock(&A.lock);
	unsigned q = A.health.q;
	pthread_mutex_unlock(&A.lock);
	return q;
}
