/* SPDX-License-Identifier: MIT */
/* Optional timing for the DSP configuration pipe. Only a single shell
 * controller starts, stops and prints. Producers can be preempted by it. */
#include "dsp_profile.h"

#ifdef CONFIG_DEBUG_FEATURES
#include <errno.h>
#include <string.h>

struct duration {
	uint64_t sum;
	uint32_t max;
};

struct counters {
	uint32_t threads, irqs, chain, miss, retries, spins, loops;
	uint32_t timeouts, sem_timeouts, errors, writes, reads;
	struct duration prep, sem, resume, spin, tx, rx, total;
	uint64_t lock, slot;
};

/* Only the memory commands and codec IDs. Avoid a full dispatch table of
 * counters in the small boards' debug images. */
#define MEMORY_IDS (DSP_CMD_READ_PROG - DSP_CMD_WRITE_DSP + 1)
#define CODEC_IDS  (DSP_CMD_MP3_DCT - DSP_CMD_FLAC_FRAME + 1)
static struct counters counters[MEMORY_IDS + CODEC_IDS];
volatile unsigned dsp_profile_epoch;

static struct counters *row(uint16_t id) {
	if (id >= DSP_CMD_WRITE_DSP && id <= DSP_CMD_READ_PROG)
		return &counters[id - DSP_CMD_WRITE_DSP];
	if (id >= DSP_CMD_FLAC_FRAME && id <= DSP_CMD_MP3_DCT)
		return &counters[MEMORY_IDS + id - DSP_CMD_FLAC_FRAME];
	return NULL;
}

static inline void add(struct duration *d, uint32_t us) {
	d->sum += us;
	if (us > d->max)
		d->max = us;
}

void dsp_profile_start(void) {
	dsp_profile_stop();
	memset(counters, 0, sizeof(counters));
	hal_irqstate_t s = hal_irq_save();
	dsp_profile_epoch++;
	hal_irq_restore(s);
}

void dsp_profile_stop(void) {
	hal_irqstate_t s = hal_irq_save();
	if (dsp_profile_epoch & 1)
		dsp_profile_epoch++;
	hal_irq_restore(s);
}

void dsp_profile_copy(unsigned epoch, uint16_t id, bool read, uint32_t us) {
	struct counters *c = row(id);
	if (!c)
		return;
	hal_irqstate_t s = hal_irq_save();
	if (epoch == dsp_profile_epoch) {
		if (read) {
			c->reads++;
			add(&c->rx, us);
		} else {
			c->writes++;
			add(&c->tx, us);
		}
	}
	hal_irq_restore(s);
}

void dsp_profile_command(uint16_t id, const struct dsp_probe *p, bool semaphore, int result) {
	uint32_t end = hal_stm_us();
	struct counters *c = row(id);
	if (!c)
		return;
	hal_irqstate_t s = hal_irq_save();
	if (p->epoch == dsp_profile_epoch) {
		c->threads++;
		c->irqs += p->irqs;
		c->chain += p->chain;
		c->miss += p->miss;
		c->retries += p->retries;
		c->loops += p->loops;
		c->timeouts += result == -ETIMEDOUT;
		c->sem_timeouts += p->sem_timeout;
		c->errors += result < 0 && result != -ETIMEDOUT;
		c->lock += p->locked - p->begin;
		c->slot += p->claimed - p->locked;
		add(&c->prep, p->submitted - p->begin);
		if (semaphore) {
			add(&c->sem, p->awake - p->submitted);
			if (p->irqs && !p->sem_timeout)
				add(&c->resume, p->awake - p->last_irq);
		}
		if (p->loops) {
			c->spins++;
			add(&c->spin, p->ack - p->awake);
		}
		add(&c->total, end - p->begin);
	}
	hal_irq_restore(s);
}

/* Never print or format while collecting. All times are elapsed STM us.
 * lock and slot are contained in prep. IRQ2 entry to thread return is
 * contained in sem, and can include other runnable work. */
void dsp_profile_print(FILE *out) {
	if (!out || (dsp_profile_epoch & 1))
		return;
	for (unsigned id = DSP_CMD_WRITE_DSP; id <= DSP_CMD_MP3_DCT; id++) {
		const struct counters *c = row(id);
		if (!c || !(c->threads || c->reads || c->writes))
			continue;
		fprintf(out,
		        "dsp-prof: id=%u threads=%lu irq=%lu chain=%lu miss=%lu retries=%lu "
		        "spins=%lu loops=%lu timeouts=%lu sem_timeouts=%lu errors=%lu writes=%lu "
		        "reads=%lu\n",
		        id, (unsigned long)c->threads, (unsigned long)c->irqs, (unsigned long)c->chain,
		        (unsigned long)c->miss, (unsigned long)c->retries, (unsigned long)c->spins,
		        (unsigned long)c->loops, (unsigned long)c->timeouts, (unsigned long)c->sem_timeouts,
		        (unsigned long)c->errors, (unsigned long)c->writes, (unsigned long)c->reads);
		fprintf(out,
		        "dsp-time: id=%u total=%llu lock=%llu slot=%llu prep=%llu sem=%llu "
		        "resume=%llu spin=%llu tx=%llu rx=%llu\n",
		        id, (unsigned long long)c->total.sum, (unsigned long long)c->lock,
		        (unsigned long long)c->slot, (unsigned long long)c->prep.sum,
		        (unsigned long long)c->sem.sum, (unsigned long long)c->resume.sum,
		        (unsigned long long)c->spin.sum, (unsigned long long)c->tx.sum,
		        (unsigned long long)c->rx.sum);
		fprintf(out,
		        "dsp-max: id=%u total=%lu prep=%lu sem=%lu resume=%lu spin=%lu tx=%lu rx=%lu\n", id,
		        (unsigned long)c->total.max, (unsigned long)c->prep.max, (unsigned long)c->sem.max,
		        (unsigned long)c->resume.max, (unsigned long)c->spin.max, (unsigned long)c->tx.max,
		        (unsigned long)c->rx.max);
	}
}
#endif
