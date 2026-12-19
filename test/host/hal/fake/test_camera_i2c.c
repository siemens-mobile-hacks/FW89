/* SPDX-License-Identifier: MIT */
/* Check the camera packet boundaries and the return to the shared primary bus. */
#include <assert.h>
#include <errno.h>
#include <hal/i2c.h>
#include <hal/os.h>
#include <pmb887x.h>
#include "camera_bus.h"

static uint32_t i2c[0xc004 / 4], gpio[128], packets[2];
static unsigned sent;
static bool locked;
static uint32_t config;
static uint64_t now;

void hal_mutex_init(hal_mutex_t *m) {
	(void)m;
}
void hal_mutex_lock(hal_mutex_t *m) {
	(void)m;
	assert(!locked);
	locked = true;
	sent = 0;
}
void hal_mutex_unlock(hal_mutex_t *m) {
	(void)m;
	assert(locked);
	locked = false;
}
uint64_t hal_time_us(void) {
	now += 100;
	return now;
}

volatile uint32_t *fake_mmio32(uint32_t addr) {
	if (addr >= GPIO_BASE + 32 && addr < GPIO_BASE + 32 + sizeof(gpio))
		return &gpio[(addr - GPIO_BASE - 32) / 4];
	assert(addr >= I2C_BASE && addr < I2C_BASE + sizeof(i2c));
	unsigned off = addr - I2C_BASE;
	if (off == 0x8000) {
		assert(locked && sent < 2);
		assert(i2c[0x20 / 4] == config && i2c[0] == 0x400 && i2c[0x18 / 4] == 0x4003d);
		assert(gpio[28] == 0x8000 && gpio[29] == 0x8000);
		assert(gpio[52] == 0x1222 && gpio[54] == 0x1244);
		return &packets[sent++];
	}
	return &i2c[off / 4];
}

static void restored(void) {
	assert(!locked && I2C_RUNCTRL == 1 && I2C_CLC == 0xa00);
	assert(I2C_ADDRCFG == (I2C_ADDRCFG_MnS | I2C_ADDRCFG_SONA | I2C_ADDRCFG_SOPE));
	assert(I2C_FDIVCFG == (10u << I2C_FDIVCFG_DEC_SHIFT | 1u << I2C_FDIVCFG_INC_SHIFT));
	assert(gpio[28] == 0x1011 && gpio[29] == 0x1011 && gpio[52] == 0x8000 && gpio[54] == 0x8000);
	assert(I2C_ICR == 0x3f && I2C_PIRQSC == 0x7f && I2C_ERRIRQSC == 15);
}

int main(void) {
	uint8_t data[2];
	gpio[52] = gpio[54] = 0x8000;
	assert(!hal_i2c_init());
	I2C_RIS = I2C_RIS_LSREQ_INT;
	I2C_PIRQSS = I2C_PIRQSS_TX_END | I2C_PIRQSS_RX;
	I2C_RXD = 0x96;
	I2C_RPSSTAT = I2C_FFSSTAT = 1;
	config = 0x280000;
	assert(!camera_transfer(0x30, 10, true, data, 1));
	assert(sent == 2 && packets[0] == 0xa60 && packets[1] == 0x61);
	assert(data[0] == 0x96 && I2C_MRPSCTRL == 1 && !I2C_ENDDCTRL);
	restored();

	config = 0x80000;
	I2C_RXD = 0x3a14;
	I2C_RPSSTAT = 2;
	assert(!camera_transfer(0x5d, 0xff, true, data, 2));
	assert(sent == 2 && packets[0] == 0xffba && packets[1] == 0xbb);
	assert(data[0] == 0x14 && data[1] == 0x3a && I2C_MRPSCTRL == 2 && I2C_ENDDCTRL == 2);
	restored();

	config = 0x280000;
	assert(!camera_transfer(0x5d, 7, false, data, 2));
	assert(sent == 1 && packets[0] == 0x3a1407ba && I2C_TPSCTRL == 4);
	restored();
	I2C_RIS = 0;
	I2C_PIRQSS = I2C_PIRQSS_NACK;
	assert(camera_transfer(0x30, 10, true, data, 1) == -EIO);
	restored();
	I2C_PIRQSS = I2C_PIRQSS_AL;
	assert(camera_transfer(0x5d, 0xff, true, data, 2) == -EIO);
	restored();
	I2C_PIRQSS = 0;
	assert(camera_transfer(0x30, 10, true, data, 1) == -ETIMEDOUT);
	restored();
}
