/* SPDX-License-Identifier: MIT */
/*
 * The S1D13732 awake, for its card controller or the camera, and asleep: the stock's bridge_wake and
 * bridge_sleep (doc/hw/sgold-s66-card.md facts 6-8 and 49), with each phone's values from its board
 * data. Asleep only the panel's bypass works.
 */
#include <board.h>
#include <hal/clk32.h>
#include <hal/os.h>
#include <hal/sgold.h>

#define BRIDGE_CHIP 0x68u /* register 0000 & FC (fact 7) */
#define TICKS_MS(n) ((n) * 4615u / 1000u + 1u)

static bool first = true;
static unsigned users;

static bool rd(uint16_t reg, uint16_t *value) {
	return hal_s66_bridge_read(reg, value);
}

static bool wr(uint16_t reg, uint16_t value) {
	return hal_s66_bridge_write(reg, value);
}

static bool bits(uint16_t reg, uint16_t set, uint16_t clear) {
	uint16_t v;

	return rd(reg, &v) && wr(reg, (uint16_t)((v & ~clear) | set));
}

bool hal_bridge_awake(void) {
	return users != 0;
}

static bool wake(const struct fw89_card_bridge *b) {
	const uint8_t *ticks = first ? b->first_ticks : b->wake_ticks;

	if (!bits(0x0180, b->bit_0180 ? 0x0800 : 0, 0x0800))
		return false;
	if (first) {
		uint16_t id = 0;
		if (!rd(0x0000, &id) || (id & 0xFC) != BRIDGE_CHIP) {
			hal_log(HAL_LOG_WARN, "bridge: 0000 reads %04x, not awake", id);
			return false;
		}
		if (!(b->first_config ? wr(0x0014, b->first_config) : bits(0x0014, 0, 1)))
			return false;
	}
	if (!wr(0x000C, 0x1027) || !wr(0x000E, b->pll) || !wr(0x0010, 0x0103) || !wr(0x0018, 0) ||
	        !bits(0x0014, 1, 0) || !wr(0x0012, 0))
		return false;
	hal_msleep(TICKS_MS(ticks[0]));
	if (!bits(0x0014, 0, 1))
		return false;
	if (ticks[1])
		hal_msleep(TICKS_MS(ticks[1]));
	if (first && (!bits(0x030C, 0, 1) || !bits(0x030C, 2, 0)))
		return false;
	return wr(0x0300, 0x0003) && bits(0x0110, 0, 1) && wr(0x0114, 0x0001) &&
	       wr(0x0100, b->reg_0100) && wr(0x0110, b->reg_0110);
}

/* Holds the bridge for up to 53 ticks: the stock draws nothing while the PLL starts. */
bool hal_bridge_wake(enum hal_bridge_user user) {
	const struct fw89_card_bridge *b = fw89_board()->card_bridge;

	if (!b)
		return false;
	if (users) {
		users |= user;
		return true;
	}
	hal_clk32_request();
	if (!wake(b)) {
		hal_clk32_release();
		return false;
	}
	first = false;
	users = user;
	return true;
}

/* The end of the session sets the panel's bypass again, the stock's last write. */
void hal_bridge_sleep(enum hal_bridge_user user) {
	const struct fw89_card_bridge *b = fw89_board()->card_bridge;

	if (!(users & user))
		return;
	users &= ~(unsigned)user;
	if (users)
		return;
	bits(0x0180, b->bit_0180 ? 0x0800 : 0, 0x0800);
	if (!b->reg_0110)
		wr(0x0110, 0);
	bits(0x0014, 1, 0);
	wr(0x0012, 0x0101);
	hal_clk32_release();
}
