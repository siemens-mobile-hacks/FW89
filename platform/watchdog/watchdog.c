/* SPDX-License-Identifier: MIT */
/* Heartbeats and the PMIC watchdog lease (platform/watchdog.h). */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <hal/os.h>
#include <hal/wdt.h>
#include <platform/watchdog.h>

struct client {
	const char *name;
	uint32_t timeout_ms;
	volatile uint64_t last_us;
	uint32_t longest_ms;
	bool used;
	volatile bool idle;
};

static struct client clients[WATCHDOG_MAX_CLIENTS];
static volatile bool stopped;
static uint64_t renewed_us;

int watchdog_register(const char *name, uint32_t timeout_ms) {
	hal_irqstate_t irq = hal_irq_save();
	int id = -ENOSPC;

	for (int i = 0; i < WATCHDOG_MAX_CLIENTS; i++) {
		if (!clients[i].used) {
			clients[i] = (struct client){name, timeout_ms, hal_time_us(), 0, true, false};
			id = i;
			break;
		}
	}
	hal_irq_restore(irq);
	if (id >= 0)
		hal_log(HAL_LOG_INFO, "wdt: %s registered, %u ms", name, (unsigned int)timeout_ms);
	return id;
}

void watchdog_unregister(int id) {
	if (id >= 0 && id < WATCHDOG_MAX_CLIENTS)
		clients[id].used = false;
}

void watchdog_beat(int id) {
	if (id >= 0 && id < WATCHDOG_MAX_CLIENTS) {
		hal_irqstate_t irq = hal_irq_save();
		uint64_t now = hal_time_us();
		uint64_t gap_ms = clients[id].idle ? 0 : (now - clients[id].last_us) / 1000u;

		clients[id].idle = false;
		if (gap_ms > clients[id].longest_ms)
			clients[id].longest_ms = gap_ms > UINT32_MAX ? UINT32_MAX : (uint32_t)gap_ms;
		clients[id].last_us = now;
		hal_irq_restore(irq);
	}
}

void watchdog_idle(int id) {
	if (id >= 0 && id < WATCHDOG_MAX_CLIENTS) {
		watchdog_beat(id);
		clients[id].idle = true;
	}
}

bool watchdog_client(int i, const char **name, uint32_t *timeout_ms, uint32_t *longest_ms) {
	if (i < 0 || i >= WATCHDOG_MAX_CLIENTS)
		return false;
	hal_irqstate_t irq = hal_irq_save();
	struct client c = clients[i];
	uint64_t now = hal_time_us();
	hal_irq_restore(irq);
	if (!c.used)
		return false;
	uint64_t gap_ms = now > c.last_us && !c.idle ? (now - c.last_us) / 1000u : 0;
	*name = c.name;
	*timeout_ms = c.timeout_ms;
	*longest_ms = gap_ms > c.longest_ms ? (gap_ms > UINT32_MAX ? UINT32_MAX : (uint32_t)gap_ms)
	                                    : c.longest_ms;
	return true;
}

void watchdog_reset_longest(void) {
	hal_irqstate_t irq = hal_irq_save();
	for (int i = 0; i < WATCHDOG_MAX_CLIENTS; i++)
		clients[i].longest_ms = 0;
	hal_irq_restore(irq);
}

void watchdog_shutdown(void) {
	hal_irqstate_t irq = hal_irq_save();
	stopped = true;
	hal_pmic_wdt_stop();
	hal_irq_restore(irq);
}

bool watchdog_check(void) {
	if (stopped)
		return false;

	uint64_t now = hal_time_us();
	for (int i = 0; i < WATCHDOG_MAX_CLIENTS; i++) {
		hal_irqstate_t irq = hal_irq_save();
		struct client c = clients[i];
		hal_irq_restore(irq);

		/* A heartbeat or registration may be newer than the time sampled above. */
		if (!c.used || c.idle || c.last_us >= now || now - c.last_us <= (uint64_t)c.timeout_ms * 1000u)
			continue;
		hal_pmic_wdt_stop();
		stopped = true;
		hal_log(HAL_LOG_ERR, "wdt: %s missed its heartbeat for %u ms, switching off", c.name,
		        (unsigned int)((now - c.last_us) / 1000));
		return false;
	}
	if (!hal_pmic_wdt_lease(WATCHDOG_LEASE_MS * 1000u)) {
		stopped = true;
		hal_log(HAL_LOG_ERR, "wdt: lease ran out, switching off");
		return false;
	}
	/* The warning a starved watchdog thread gives before a later lapse switches off silently. */
	if (renewed_us != 0 && now - renewed_us > WATCHDOG_LEASE_MS * 1000u / 2)
		hal_log(HAL_LOG_WARN, "wdt: lease renewed late, %u ms after the last (lease %u ms)",
		        (unsigned int)((now - renewed_us) / 1000), (unsigned int)WATCHDOG_LEASE_MS);
	renewed_us = now;
	/* The pin is served here, at the stock's period, not by the OS tick. */
	hal_pmic_wdt_serve();
	return true;
}
