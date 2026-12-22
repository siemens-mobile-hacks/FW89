/* SPDX-License-Identifier: MIT */
/* S66 end-of-transfer states, including physical reads missing IRQE. */
#include "sgold_stop.h"
#include <stdlib.h>

static uint32_t status, next, whb, ticks;
static unsigned reads, writes, step = 1000;

volatile uint32_t *fake_mmio32(uint32_t addr) {
	if (addr == I2C_BASE + 0x10)
		return reads++ ? &next : &status;
	if (addr != I2C_BASE + 0x20)
		abort();
	writes++;
	return &whb;
}

uint32_t hal_stm_us(void) {
	ticks += step;
	return ticks;
}

static void check(uint32_t first, uint32_t second, bool expect, unsigned releases) {
	status = first;
	next = second;
	whb = reads = writes = 0;
	ticks = UINT32_MAX - 1500;
	if (s66_stop() != expect || writes != releases || reads > 4 ||
	        whb != (releases ? I2C_WHBSYSCON_CLRBUM : 0))
		abort();
}

int main(void) {
	const uint32_t idle = 0x02080028, busy = idle | I2C_SYSCON_BB | I2C_SYSCON_BUM;
	check(idle, 0, true, 0);
	check(0x000800a0, 0, true, 0);
	check(busy, idle, true, 1);
	check(busy, busy | I2C_SYSCON_IRQE, true, 1);
	check(busy, busy, false, 1);
	check(idle | I2C_SYSCON_BUM, idle | I2C_SYSCON_BUM, false, 0);
	check(idle | I2C_SYSCON_AL, idle, false, 0);
	check(busy, idle | I2C_SYSCON_IRQP | I2C_SYSCON_IRQE, false, 1);
	check(0, idle, false, 0);
	/* Held off past the deadline between two looks: the bus was released meanwhile. */
	step = 10000;
	check(busy, idle, true, 1);
	check(busy, busy, false, 1);
	return 0;
}
