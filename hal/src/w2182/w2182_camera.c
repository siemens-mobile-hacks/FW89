/* SPDX-License-Identifier: MIT */
/* S75 camera, doc/hw/s75-camera.md. The caller owns the idle display bus. */
#include <board.h>
#if FW89_IMAGE_HAS_S75
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <hal/camera.h>
#include <hal/clk32.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/w2182.h>
#include <siecamera.h>
#include "w2182-internal.h"

static const struct w2182_io *bus;
/* Sensor-only entry points of siecamera/src/internal.h. */
int sensor_probe(struct siecamera *c);
int sensor_program(struct siecamera *c);

static void wr(unsigned reg, uint32_t value) {
	w2182_seq_write(bus, reg, value);
}

static uint32_t rd(unsigned reg) {
	bus->bus_write16(W2182_BUS_STATUS_ATI, 0);
	bus->bus_write32(W2182_BUS_DATA, W2182_BUS_REG_CMD + reg);
	return bus->bus_read32(W2182_BUS_DATA);
}

static int transaction(unsigned addr, uint8_t *bytes, size_t n) {
	bool read = addr & 1;
	wr(0xf10, addr);
	if (!read)
		for (size_t i = 0; i < n; i++)
			wr(0xf10, bytes[i]);
	wr(0xf0c, 0x10000100 | n);
	wr(0xf08, read ? 0x080817c0 : 0x080813c0);
	uint64_t start = hal_time_us();
	uint32_t status;
	do {
		status = rd(0xf08);
		if (hal_time_us() - start > 20000) {
			wr(0xf08, 0x080800e7);
			return -ETIMEDOUT;
		}
	} while ((status & 0x1000) || !(status & 7));
	wr(0xf08, status | 7);
	if ((status & 7) != 1)
		return -EIO;
	if (read)
		for (size_t i = 0; i < n; i++)
			bytes[i] = rd(0xf10);
	return 0;
}

int hal_camera_bridge_i2c(
        void *ctx, uint8_t addr, uint8_t reg, bool read, uint8_t *data, size_t n) {
	(void)ctx;
	uint8_t out[3] = {reg};
	if (n > 2)
		return -EINVAL;
	if (!read)
		memcpy(out + 1, data, n);
	int ret = transaction(addr * 2, out, read ? 1 : n + 1);
	if (!ret && read)
		ret = transaction(addr * 2 + 1, data, n);
	return ret;
}

/* The last two descriptors are separate mode switches. */
static int program(struct siecamera *c, unsigned first, unsigned end) {
	const struct siecamera_script *all = c->script;
	size_t pos = 0, begin = 0;
	for (unsigned i = 0; i < end; i++) {
		if (i == first)
			begin = pos;
		if (pos >= all->size)
			return -EINVAL;
		pos += 1 + all->data[pos] * (all->id == 10 ? 4 : 2);
	}
	if (pos > all->size)
		return -EINVAL;
	struct siecamera_script part = {
	        all->id, all->data + begin, pos - begin, all->tables + first, end - first, NULL, 0};
	c->script = &part;
	int ret = sensor_program(c);
	c->script = all;
	return ret;
}

/* Ten reference periods at 12 MHz. See doc/hw/s75-camera.md. */
static unsigned pll_count(uint32_t range, unsigned dac) {
	wr(0x88, range | (dac << 20));
	hal_udelay(5);
	uint32_t old = rd(0x94);
	uint32_t test = (old & ~0x31fu) | 1;
	wr(0x94, test | 0x200);
	wr(0x94, test);
	wr(0x94, test | 0x100);
	hal_udelay(20);
	unsigned count = (rd(0xa0) & 4) ? 256 : (rd(0x94) >> 16) & 255;
	wr(0x94, old & ~0x300u);
	return count;
}

static int calibrate(void) {
	static const uint8_t codes[] = {7, 6, 11, 10, 14, 9};
	for (unsigned gain = 0; gain < 8; gain++) {
		for (unsigned offset = 0; offset < 4; offset++) {
			uint32_t range = 0x2b000140 | (gain << 11) | (offset << 14);
			unsigned high = pll_count(range, 13);
			if (high <= 1)
				return -EIO;
			if (high < 160)
				continue;
			for (unsigned i = 0; i < sizeof(codes); i++) {
				unsigned low = pll_count(range, codes[i]);
				if (low <= 1)
					continue;
				if (low > 160)
					return -ERANGE;
				uint32_t trim = codes[3 + i / 2] << 20;
				wr(0x88, range | trim);
				hal_udelay(5);
				wr(0x84, 0x45101f01);
				hal_udelay(1);
				wr(0x88, (range | trim) & ~0x40u);
				wr(0x88, range & ~0x40u);
				hal_udelay(400);
				return 0;
			}
			return -EIO;
		}
	}
	return -ERANGE;
}

static int clocks(void) {
	wr(0x8c, 0x08040040);
	wr(0xb4, 0x5100016d);
	wr(0xb8, 0x4088);
	hal_msleep(2);
	wr(0x84, 0x09101f01);
	wr(0x88, 0x2b000103);
	wr(0x88, 0x2b000102);
	wr(0x88, 0x2b000100);
	int ret = calibrate();
	if (ret)
		return ret;
	wr(0xb8, 0x408c);
	wr(0x8c, 0x08040041);
	wr(0x84, 0x09101f01);
	wr(0x8c, 0x08040841);
	wr(0x9c, rd(0x9c) | 0x2000);
	wr(0x190, 0x9fff8000);
	wr(0x19c, 0x7ddd7333);
	wr(0x18c, 0x00600011);
	wr(0x198, 0x01700031);
	wr(0x198, 0x81700031);
	wr(0x198, 0x01700031);
	wr(0x194, 0x2c002a4a);
	return 0;
}

static void power(bool on, bool micron) {
	if (on) {
		hal_gpio_write(W2182_PIN_CIF_PD, true);
		hal_msleep(97);
		wr(0xc0, micron ? 0x4d : 0x7d);
		wr(0x83c, 0x1a310);
		hal_msleep(15);
		wr(0xf08, 0x080800e7);
		wr(0xf0c, 0x10000000);
	} else {
		wr(0x83c, 0xa300);
		wr(0xc0, rd(0xc0) & ~0x40u);
		hal_gpio_write(W2182_PIN_CIF_PD, false);
	}
}

void hal_camera_bridge_close(void) {
	hal_w2182_bypass(false);
	wr(0x820, 0);
	wr(0x810, 0x4000);
	power(false, false);
	wr(0x18c, 0x706a0010);
	wr(0x8c, 0x08040040);
	wr(0x88, (rd(0x88) & ~0xf00040u) | 1);
	hal_w2182_bypass(true);
	hal_clk32_release();
}

int hal_camera_bridge_open(struct siecamera *c) {
	if (!hal_w2182_boost_safe() || !hal_w2182_bypassed())
		return -ENODEV;
	bus = w2182_host_bus();
	hal_clk32_request();
	int ret = hal_w2182_bypass(false);
	if (ret) {
		hal_w2182_bypass(true);
		hal_clk32_release();
		return ret;
	}
	ret = clocks();
	if (!ret) {
		power(true, false);
		ret = sensor_probe(c);
		power(false, false);
	}
	if (!ret) {
		power(true, c->sensor->id == 10);
		ret = program(c, 0, c->script->table_count - 1);
		c->exposure = 0;
		wr(0x83c, 0xa310);
	}
	if (ret)
		hal_camera_bridge_close();
	else
		hal_w2182_bypass(true);
	hal_log(HAL_LOG_INFO, "camera: W2182 open %d", ret);
	return ret;
}

int hal_camera_bridge_exposure(struct siecamera *c, int level) {
	int ret = hal_w2182_bypass(false);
	if (!ret)
		ret = siecamera_exposure(c, level);
	hal_w2182_bypass(true);
	return ret;
}

#define FRAME_BASE 0x800000u

static void configure(unsigned w, unsigned h, bool preview) {
	unsigned width = preview ? 640 : w, height = preview ? 480 : h;
	unsigned top = height == 960 ? 32 : 0;
	wr(0x810, 0x4080);
	wr(0x814, 0x810);
	wr(0x81c, 5);
	wr(0x824, 0x18);
	wr(0x808, ((top + height - 1) << 16) | top);
	wr(0x80c, width << 17);
	/* Three 16-line input banks in SRAM. VP consumes the same FIFO. */
	wr(0x1308, 0x22);
	wr(0x13a0, 0x86020);
	for (unsigned i = 0; i < 3; i++) {
		unsigned y = 0x100000 + i * width * 32;
		for (unsigned j = 0; j < 3; j++) {
			unsigned plane = y + (j ? width * (8 + 8 * j) : 0);
			wr(0x130c + i * 12 + j * 4, plane);
			wr(0x13a4 + i * 12 + j * 4, plane);
		}
	}
	wr(0x133c, width);
	wr(0x1340, 0xf0000 | (width - 1));
	wr(0x1344, 15);
	wr(0x1348, 8);
	wr(0x13d4, width);
	wr(0x13d8, ((height - 1) << 16) | (width - 1));
	wr(0x13dc, 0xf000f);
	wr(0x13e0, 8);
	wr(0x13ec, 0x56);
	wr(0xc28, 0x110);
	wr(0xc1c, (width << 16) | height);
	wr(0xc10, 0x886054 | (preview ? 0x100 : 0));
	/* A single complete planar 4:2:0 output in SDRAM. */
	wr(0x1354, 0x60060);
	wr(0x1358, FRAME_BASE);
	wr(0x135c, FRAME_BASE + w * h);
	wr(0x1360, FRAME_BASE + w * h * 5 / 4);
	wr(0x1388, w);
	wr(0x138c, ((h - 1) << 16) | (w - 1));
	wr(0x1390, preview ? 0x70007 : 0xf000f);
	wr(0x1394, 8);
	wr(0x1350, 0x71f);
	wr(0x13e8, 0x71f);
	wr(0x139c, 0x71f);
}

static void burst(bool on) {
	bus->bus_write16(W2182_BUS_STATUS_ATI, 6);
	uint8_t config = bus->bus_read8(0);
	bus->bus_write16(W2182_BUS_STATUS_ATI, 6);
	bus->bus_write8(0, on ? config | 128 : config & 127);
	bus->bus_write16(W2182_BUS_STATUS_ATI, 6);
	bus->bus_read8(0);
}

static void words(unsigned offset, uint32_t *out, unsigned bytes) {
	bus->bus_write16(W2182_BUS_STATUS_ATI, 0);
	bus->bus_write32(0, FRAME_BASE + offset);
	bus->bus_read32s(0, out, bytes / 4);
}

/* Pack the second luma row and the two chroma rows as siecamera_frame_pair expects. A row pair is
 * made in rows, which stays in the cache, and copied out whole: a single store to the frame would
 * cost more than four words at once (doc/hardware-profiling.md). */
static int copy_frame(unsigned w, unsigned h, uint8_t *frame, volatile bool *abort) {
	uint32_t *rows = malloc(4 * w);
	if (!rows)
		return -ENOMEM;
	burst(true);
	for (unsigned p = 0; p < h / 2 && !*abort; p++, frame += 3 * w) {
		const uint32_t *y = rows, *cb = y + w / 4, *cr = cb + w / 8;
		uint32_t *packed = rows + w / 2;
		words(2 * p * w, rows, w);
		memcpy(frame, rows, w);
		words((2 * p + 1) * w, rows, w);
		words(w * h + p * w / 2, rows + w / 4, w / 2);
		words(w * h * 5 / 4 + p * w / 2, rows + w * 3 / 8, w / 2);
		for (unsigned x = 0; x < w; x += 16, y += 4, cb += 2, cr += 2, packed += 8) {
			packed[0] = y[0];
			packed[1] = y[1];
			packed[2] = y[2];
			packed[3] = y[3];
			packed[4] = cb[0];
			packed[5] = cb[1];
			packed[6] = cr[0];
			packed[7] = cr[1];
		}
		memcpy(frame + w, rows + w / 2, 2 * w);
	}
	burst(false);
	free(rows);
	return *abort ? -ECANCELED : 0;
}

int hal_camera_bridge_capture(struct siecamera *c, const struct siecamera_geometry *g,
        uint8_t *frame, volatile bool *abort) {
	bool preview = g->width == 320;
	unsigned count = c->script->table_count;
	int ret = hal_w2182_bypass(false);
	if (ret) {
		hal_w2182_bypass(true);
		return ret;
	}
	configure(g->width, g->height, preview);
	if (!preview)
		ret = program(c, count - 1, count);
	if (!ret) {
		wr(0x820, 1);
		uint64_t start = hal_time_us();
		while (!(rd(0x139c) & 2)) {
			if (*abort) {
				ret = -ECANCELED;
				break;
			}
			if (hal_time_us() - start > 1200000) {
				hal_log(HAL_LOG_ERR, "camera: W2182 timeout %lx %lx", (unsigned long)rd(0x1350),
				        (unsigned long)rd(0x139c));
				ret = -ETIMEDOUT;
				break;
			}
			hal_msleep(1);
		}
		wr(0x820, 0);
		if (!ret)
			ret = copy_frame(g->width, g->height, frame, abort);
	}
	if (!preview) {
		/* The startup tables set the brightness too. */
		int restore = program(c, 0, count - 1);
		if (!restore && c->exposure)
			restore = siecamera_exposure(c, c->exposure);
		if (!ret)
			ret = restore;
	}
	hal_w2182_bypass(true);
	return ret;
}
#endif
