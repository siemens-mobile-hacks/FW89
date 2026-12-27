/* SPDX-License-Identifier: MIT */
#include "bluemoon_sleep.h"

#include <string.h>

enum {
	QUIET_US = 62500,      /* the stock's timer of 100 slots */
	REFUSED_US = 5000000,  /* the stock asks again every QUIET_US, which would keep the phone awake */
	ANSWER_US = 1000000,
	WAKE_TRIES = 3,
	PREPARE = 0xfc07, ENTER = 0xfc0b, LEAVE = 0xfc0c,
	EV_COMPLETE = 0x0e, EV_VENDOR = 0xff, VEN_ASLEEP = 0x0c, VEN_AWAKE = 0x0d,
};

void moon_reset(struct moon *m, uint32_t wake_us, bool wake_flag, uint32_t now) {
	memset(m, 0, sizeof(*m));
	m->wake_us = wake_us;
	m->wake_flag = wake_flag;
	moon_traffic(m, now);
}

void moon_traffic(struct moon *m, uint32_t now) {
	m->since = now;
	m->quiet = QUIET_US;
}

static unsigned expect(struct moon *m, enum moon_state state, uint32_t due, unsigned actions) {
	m->state = state;
	m->due = due;
	return actions;
}

static unsigned fall_asleep(struct moon *m) {
	m->state = MOON_ASLEEP;
	m->stopped = true;
	m->sleeps++;
	return MOON_STOP;
}

static unsigned start(struct moon *m) {
	bool was = m->stopped;
	m->stopped = false;
	return was ? MOON_START : 0;
}

unsigned moon_rest(struct moon *m, uint32_t now) {
	if (m->given_up || now - m->since < m->quiet)
		return 0;
	if (m->state == MOON_DOZING)
		return fall_asleep(m);
	if (m->state != MOON_AWAKE)
		return 0;
	return m->prepared ? expect(m, MOON_ENTERING, now + ANSWER_US, MOON_ENTER)
	                   : expect(m, MOON_PREPARING, now + ANSWER_US, MOON_PREPARE);
}

static bool waits(const struct moon *m) {
	return m->state == MOON_PREPARING || m->state == MOON_ENTERING || m->state == MOON_WAKING ||
	       m->state == MOON_LEAVING;
}

unsigned moon_poll(struct moon *m, uint32_t now) {
	if (!waits(m) || (int32_t)(now - m->due) < 0)
		return 0;
	if (m->state == MOON_PREPARING || m->state == MOON_ENTERING) {
		/* Without FC0B's answer it may sleep all the same: the next packet wakes it first. */
		m->state = m->state == MOON_ENTERING ? MOON_DOZING : MOON_AWAKE;
		m->given_up = true;
		return MOON_READY;
	}
	if (m->tries >= WAKE_TRIES)
		return MOON_FAILED;
	m->tries++;
	m->retries++;
	return expect(m, MOON_LEAVING, now + ANSWER_US, MOON_LINE_LOW | MOON_LEAVE);
}

static unsigned answered(struct moon *m, unsigned op, uint8_t status, uint32_t now) {
	if (op == PREPARE) {
		m->prepared = true;
		if (m->state != MOON_PREPARING)
			return 0;
		m->state = MOON_AWAKE;
		return MOON_READY;
	}
	if (op == LEAVE) /* the stock waits for FF 0D even now */
		return expect(m, MOON_WAKING, now + m->wake_us, MOON_LINE_HIGH | MOON_READY);
	if (m->state != MOON_ENTERING && m->state != MOON_DOZING)
		return 0;
	if (!status)
		return fall_asleep(m) | MOON_READY;
	m->state = MOON_AWAKE;
	m->prepared = false;
	m->refused = status;
	m->refusals++;
	m->since = now;
	m->quiet = REFUSED_US;
	return MOON_READY;
}

bool moon_event(struct moon *m, const uint8_t *e, size_t size, uint32_t now, unsigned *actions) {
	*actions = 0;
	if (size >= 6 && e[0] == EV_COMPLETE) {
		unsigned op = e[3] | e[4] << 8;
		if (op != PREPARE && op != ENTER && op != LEAVE)
			return false;
		*actions = answered(m, op, e[5], now);
		return true;
	}
	if (size < 3 || e[0] != EV_VENDOR || (e[2] != VEN_ASLEEP && e[2] != VEN_AWAKE))
		return false;
	if (e[2] == VEN_ASLEEP) {
		if (m->state <= MOON_ENTERING)
			m->state = MOON_DOZING;
		return true;
	}
	if (m->wake_flag && (size < 4 || !e[3])) {
		moon_write(m, now, actions);
		return true;
	}
	m->state = MOON_AWAKE;
	m->prepared = false;
	m->tries = 0;
	moon_traffic(m, now);
	*actions = MOON_LINE_LOW | MOON_READY;
	return true;
}

unsigned moon_call(struct moon *m, uint32_t now) {
	m->calls++;
	m->prepared = false;
	return expect(m, MOON_LEAVING, now + ANSWER_US, start(m) | MOON_LINE_LOW | MOON_LEAVE);
}

bool moon_write(struct moon *m, uint32_t now, unsigned *actions) {
	if (m->state == MOON_AWAKE) {
		moon_traffic(m, now);
		return true;
	}
	if (m->state == MOON_ASLEEP || m->state == MOON_DOZING) {
		m->wakes++;
		m->prepared = false;
		m->tries = 0;
		*actions |= expect(m, MOON_WAKING, now + m->wake_us, start(m) | MOON_LINE_HIGH);
	}
	return false;
}

uint32_t moon_left(const struct moon *m, uint32_t now, bool rest) {
	uint32_t end = m->due;
	if (!waits(m)) {
		if (!rest || m->given_up || m->state == MOON_ASLEEP)
			return UINT32_MAX;
		end = m->since + m->quiet;
	}
	return (int32_t)(end - now) > 0 ? end - now : 0;
}
