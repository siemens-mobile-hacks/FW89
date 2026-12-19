/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <errno.h>
#include <string.h>
#include <board.h>
#include <hal/os.h>
#include <hal/camera.h>
#include <platform/camera.h>
#include <platform/cpu.h>

static enum cpu_level level;
void cpu_request(enum cpu_client client, enum cpu_level min) {
	assert(client == CPU_CLIENT_CAMERA);
	level = min;
}
#include <pmb887x.h>
#include "sensor.h"

static struct fw89_board board;
static uint32_t regs[64], gpio[128], con3, osc;
static uint64_t now;
static uint8_t dma[HAL_CAMERA_BYTES], bgr[CAMERA_BGR_BYTES];
static int transfers, fail_at = -1, version, clean, invalidated;
static bool busy, missing;
static uint8_t writes[64][3];
static unsigned delays[32], delay_count;

const struct fw89_board *fw89_board(void) {
	return &board;
}
volatile uint32_t *fake_mmio32(uint32_t a) {
	if (a >= CIF_BASE && a < CIF_BASE + sizeof(regs))
		return &regs[(a - CIF_BASE) / 4];
	if (a >= GPIO_BASE + 32 && a < GPIO_BASE + 32 + sizeof(gpio))
		return &gpio[(a - GPIO_BASE - 32) / 4];
	if (a == VIC_BASE)
		return &regs[63];
	if (a == CGU_BASE + 0xb4)
		return &con3;
	assert(a == CGU_BASE + 0xa0);
	return &osc;
}
hal_irqstate_t hal_irq_save(void) {
	return 0;
}
void hal_irq_restore(hal_irqstate_t s) {
	assert(!s);
}
void hal_log(enum hal_log_level l, const char *fmt, ...) {
	(void)l;
	(void)fmt;
}
void *hal_dma_alloc(size_t size) {
	assert(size == sizeof(dma));
	return dma;
}
bool hal_dma_reachable(const void *p, size_t n) {
	return p == dma && n == sizeof(dma);
}
void hal_dcache_clean(const void *p, size_t n) {
	assert(hal_dma_reachable(p, n));
	clean++;
}
void hal_dcache_invalidate(void *p, size_t n) {
	assert(hal_dma_reachable(p, n));
	invalidated++;
}
uint64_t hal_time_us(void) {
	return now;
}
void hal_msleep(uint32_t ms) {
	if (ms > 1)
		delays[delay_count++] = ms;
	now += ms * 1000;
	if (busy)
		regs[0x28 / 4] = BIT(16);
}
int camera_transfer(uint8_t addr, uint8_t reg, bool read, uint8_t *data, size_t n) {
	assert(n == (addr == 0x30 ? 1 : 2));
	assert(transfers < 64);
	int index = transfers++;
	if (index == fail_at || missing)
		return -EIO;
	if (!read) {
		writes[index][0] = reg;
		memcpy(writes[index] + 1, data, n);
	} else if (addr == 0x30) {
		assert(reg == 10 || reg == 11);
		data[0] = reg == 10 ? 0x96 : version;
	} else {
		assert(addr == 0x5d && reg == 0xff && writes[index - 1][0] == 0xf0);
		data[0] = 0x14;
		data[1] = 0x3a;
	}
	return 0;
}

int main(void) {
	const struct camera_script list[] = {{8, NULL, 0}, {9, NULL, 0}, {10, NULL, 0}, {0}}, *found;
	version = 0x57;
	assert(!camera_probe(list, &found) && found->id == 8 && transfers == 2);
	version = 0;
	assert(!camera_probe(list, &found) && found->id == 10 && transfers == 8);
	transfers = 0;
	uint8_t table[1 + 4 * 4 + 8 * 5] = {
	        4, 1, 0, 0x34, 0x12, 2, 0, 4, 3, 0xff, 0xff, 2, 0, 3, 1, 6, 5};
	for (size_t i = 17; i < sizeof(table); i += 5)
		table[i] = 1;
	struct camera_script script = {10, table, sizeof(table)};
	assert(!camera_program(&script) && transfers == 21);
	assert(!memcmp(
	        writes, (uint8_t[]){0xf0, 0, 0, 1, 0x12, 0x34, 2, 3, 4, 0xf0, 0, 1, 3, 5, 6}, 15));
	assert(delays[0] == 10);
	fail_at = transfers;
	assert(camera_program(&script) == -EIO && transfers == fail_at + 1);
	script.size = 2;
	assert(camera_program(&script) == -EINVAL);
	transfers = delay_count = 0;
	fail_at = -1;
	board.phone = FW89_PHONE_S75;
	assert(camera_open() == -ENODEV && !con3);
	board.phone = FW89_PHONE_E71;
	assert(camera_open() == -ENODEV && !transfers);
	CIF_ID = 0xf052c012;
	missing = true;
	assert(camera_open() == -ENODEV && !gpio[113] && !(con3 & CGU_CON3_CLKOUT2_EN));
	missing = false;
	version = 0x52;
	delay_count = 0;
	assert(!camera_open() && camera_open() == -EBUSY && level == CPU_LEVEL_52M);
	assert(delays[0] == 148 && delays[1] == 97 && delays[2] == 10);
	assert(gpio[113] == 0x700 && (con3 & CGU_CON3_CLKOUT2_EN));
	memset(dma, 128, sizeof(dma));
	dma[0] = 235;
	dma[CAMERA_WIDTH * (CAMERA_HEIGHT - 1)] = 16;
	regs[0xa8 / 4] = 2;
	assert(!camera_frame(bgr) && clean == 1 && invalidated == 2);
	assert(bgr[0] == 0 && bgr[CAMERA_BGR_BYTES - 3 * CAMERA_WIDTH] == 255);
	assert(regs[0x38 / 4] == sizeof(dma) && regs[0x30 / 4] - regs[0x2c / 4] == 76800);
	assert(regs[0x34 / 4] - regs[0x30 / 4] == 19200);
	assert(regs[0x70 / 4] == 1 << 20 && regs[0x74 / 4] == 1 << 20);
	assert(regs[0x20 / 4] == 0x550 && regs[0x84 / 4] == 32);
	assert(camera_frame(NULL) == -EINVAL);
	/* A red patch in the bottom left of the displayed image. */
	dma[CAMERA_WIDTH * (CAMERA_HEIGHT - 1)] = 81;
	dma[CAMERA_WIDTH * (CAMERA_HEIGHT * 5 / 4) - CAMERA_WIDTH / 2] = 90;
	dma[sizeof(dma) - CAMERA_WIDTH / 2] = 240;
	assert(!camera_frame(bgr) && !bgr[0] && !bgr[1] && bgr[2] >= 254);
	regs[0xa8 / 4] = 6;
	assert(camera_frame(bgr) == -EIO);
	regs[0xa8 / 4] = 0;
	assert(camera_frame(bgr) == -ETIMEDOUT);
	assert(!camera_close() && level == CPU_LEVEL_6M5 && !gpio[113] && !gpio[78] &&
	        !(con3 & CGU_CON3_CLKOUT2_EN));
	assert(!camera_open());
	busy = true;
	assert(camera_frame(bgr) == -ETIMEDOUT);
	assert(camera_close() == -ETIMEDOUT && level == CPU_LEVEL_52M && !gpio[113]);
	assert(camera_open() == -EBUSY);
}
