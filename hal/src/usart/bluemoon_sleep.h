/* SPDX-License-Identifier: MIT */
/*
 * The BlueMoon's low-power mode as the SGOLD stocks use it (doc/hw/bluetooth-stock.md, "BlueMoon
 * sleep"): what to do and when, without registers. The caller masks interrupts and carries out the
 * actions in the order of their bits.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum moon_state {
	MOON_AWAKE,
	MOON_PREPARING, /* FC07 without its answer */
	MOON_ENTERING,  /* FC0B without its answer */
	MOON_DOZING,    /* the controller sleeps, USART1 still runs */
	MOON_ASLEEP,
	MOON_WAKING,    /* our line is high, until FF 0D */
	MOON_LEAVING,   /* FC0C without its answer */
};

enum moon_action {
	MOON_START = 1,      /* USART1 */
	MOON_LINE_HIGH = 2,  /* WAKEUP_BT */
	MOON_LINE_LOW = 4,
	MOON_PREPARE = 8,    /* FC07 01 */
	MOON_ENTER = 0x10,   /* FC0B */
	MOON_LEAVE = 0x20,   /* FC0C */
	MOON_STOP = 0x40,    /* USART1 */
	MOON_READY = 0x80,   /* whoever waits looks again */
	MOON_FAILED = 0x100, /* it doesn't wake */
};

struct moon {
	enum moon_state state;
	bool prepared;
	bool stopped;    /* USART1 */
	bool given_up;   /* it left a command of this mode unanswered: no sleep until the next open */
	uint8_t tries;
	uint8_t refused; /* FC0B's last status */
	uint32_t since;  /* the last traffic or refusal */
	uint32_t quiet;  /* how long to leave it alone after that */
	uint32_t due;    /* while something is waited for */
	uint32_t wake_us;
	bool wake_flag;  /* FF 0D counts with a parameter other than 0 only */
	uint32_t sleeps, calls, wakes, retries, refusals;
};

void moon_reset(struct moon *m, uint32_t wake_us, bool wake_flag, uint32_t now);
void moon_traffic(struct moon *m, uint32_t now);
/* The service has nothing to do: a step towards the sleep. */
unsigned moon_rest(struct moon *m, uint32_t now);
/* What has waited too long. */
unsigned moon_poll(struct moon *m, uint32_t now);
/* An event of the controller, from its code on. True: it is one of this mode's and nobody else's. */
bool moon_event(struct moon *m, const uint8_t *event, size_t size, uint32_t now, unsigned *actions);
/* The controller's line rose. */
unsigned moon_call(struct moon *m, uint32_t now);
/* True: a packet may go out now. */
bool moon_write(struct moon *m, uint32_t now, unsigned *actions);
/* Microseconds until moon_poll() or, with rest, moon_rest() has something to do; UINT32_MAX: never. */
uint32_t moon_left(const struct moon *m, uint32_t now, bool rest);
