/* SPDX-License-Identifier: MIT */
/* The camera behind the W2182, doc/hw/s75-camera.md. The caller owns the idle display bus. */
#include <board.h>
#if FW89_IMAGE_HAS_W2182
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <hal/camera.h>
#include <hal/clk32.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/w2182.h>
#include <siecamera.h>
#include "w2182-capture.h"

static const struct w2182_io *bus;
/* Sensor-only entry points of siecamera/src/internal.h. */
int sensor_probe(struct siecamera *c);
int sensor_program(struct siecamera *c);

static void wr(unsigned reg, uint32_t value) {
	w2182_seq_write(bus, reg, value);
}

static uint32_t rd(unsigned reg) {
	return w2182_read(bus, reg);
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
	for (;;) {
		/* The time before the look: a thread held off for longer still sees the finished transfer.
		 */
		bool past = hal_time_us() - start > 20000;
		status = rd(0xf08);
		if (!(status & 0x1000) && (status & 7))
			break;
		if (past) {
			wr(0xf08, 0x080800e7);
			return -ETIMEDOUT;
		}
	}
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

static struct {
	uint32_t pll;       /* what 0x88 settled at */
	unsigned high, low; /* the counts that bracket the target of 160 */
} trim_result;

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
				trim_result.pll = range | trim;
				trim_result.high = high;
				trim_result.low = low;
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

/* How the chip answers reads: the stock sets this once, before the clocks (doc/hw/w2182.md fact 20). */
static int host_interface(void) {
	static const enum hal_w2182_stage stages[] = {HAL_W2182_STAGE_CLK28, HAL_W2182_STAGE_CLK18,
	        HAL_W2182_STAGE_CLK24, HAL_W2182_STAGE_IDX5};
	int ret = 0;
	for (unsigned i = 0; i < sizeof(stages) / sizeof(*stages) && !ret; i++)
		ret = hal_w2182_stage(stages[i]);
	return ret;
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
	return w2182_memory_start(bus);
}

/* For the log: a phone's own faults show in it (doc/camera.md, "On the phone"). */
static void check_memory(const char *when, bool write) {
	uint32_t *work = malloc(W2182_CHECK_WORDS * 4);
	if (!work)
		return;
	struct w2182_memory_check r;
	uint64_t start = hal_time_us();
	w2182_memory_check(bus, write, work, &r);
	uint32_t us = (uint32_t)(hal_time_us() - start);
	free(work);
	bool bad = r.single || r.burst || r.sram;
	hal_log(bad ? HAL_LOG_ERR : HAL_LOG_INFO,
	        "camera: W2182 memory %s: wrong %u single %u burst %u SRAM, up %lx down %lx first %lx, "
	        "ready %d, %lu us",
	        when, r.single, r.burst, r.sram, (unsigned long)r.rose, (unsigned long)r.fell,
	        (unsigned long)r.first, r.ready, (unsigned long)us);
}

static void log_registers(void) {
	static const uint16_t regs[] = {0x18, 0x24, 0x28, 0x84, 0x88, 0x8c, 0x98, 0x9c, 0x180, 0x18c,
	        0x190, 0x194, 0x198, 0x19c, 0x1a0, 0x1b8, 0x1c4, 0x1cc, 0x1f4};
	hal_log(HAL_LOG_INFO, "camera: W2182 PLL %lx, counts %u and %u", (unsigned long)trim_result.pll,
	        trim_result.high, trim_result.low);
	/* A log line holds about 150 characters. */
	for (unsigned i = 0; i < sizeof(regs) / sizeof(*regs); i += 8) {
		char line[8 * 13 + 1];
		size_t n = 0;
		for (unsigned k = i; k < i + 8 && k < sizeof(regs) / sizeof(*regs); k++)
			n += (size_t)snprintf(
			        line + n, sizeof(line) - n, " %x=%lx", regs[k], (unsigned long)rd(regs[k]));
		hal_log(HAL_LOG_INFO, "camera: W2182%s", line);
	}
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

static bool viewing;       /* a viewfinder picture is under way or waits in memory */
static bool view_set;      /* the path stands as the last viewfinder picture left it */
static uint64_t viewed_at; /* its start */
static uint64_t view_middle;
static unsigned views; /* since the camera opened */
static enum {
	SENSOR_VIEW,
	SENSOR_CHANGING,
	SENSOR_FULL
} sensor;
/* The OV9650's registers 13, 00, 04, 10 and A1 from before a still: control, gain and exposure. */
static struct {
	uint8_t control, gain, low, middle, high;
} exposure_before;

static void view_stop(void) {
	int ret = w2182_capture_stop(bus);
	if (ret)
		hal_log(HAL_LOG_WARN, "camera: W2182 does not stop %d", ret);
	viewing = false;
	view_set = false;
}

void hal_camera_bridge_close(void) {
	hal_w2182_bypass(false);
	view_stop();
	wr(0x810, 0x4000);
	power(false, false);
	w2182_memory_stop(bus);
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
	ret = host_interface();
	if (!ret)
		ret = clocks();
	log_registers();
	if (!ret) {
		check_memory("at start", true);
		power(true, false);
		ret = sensor_probe(c);
		power(false, false);
	}
	if (!ret) {
		power(true, c->sensor->id == 10);
		ret = program(c, 0, c->script->table_count - 1);
		c->exposure = 0;
		sensor = SENSOR_VIEW;
		views = 0;
		wr(0x83c, 0xa310);
	}
	if (ret)
		hal_camera_bridge_close();
	else
		hal_w2182_bypass(true);
	hal_log(HAL_LOG_INFO, "camera: W2182 open %d", ret);
	return ret;
}

static int sensor_get(struct siecamera *c, uint8_t reg, uint8_t *value) {
	return hal_camera_bridge_i2c(NULL, c->sensor->address, reg, true, value, 1);
}

static int sensor_put(struct siecamera *c, uint8_t reg, unsigned value) {
	uint8_t byte = (uint8_t)value;
	return hal_camera_bridge_i2c(NULL, c->sensor->address, reg, false, &byte, 1);
}

static int control_exposure(struct siecamera *c, bool on) {
	/* Gain and exposure control; white balance stays as it is. */
	return sensor_put(c, 0x13, on ? exposure_before.control : exposure_before.control & 0xe2);
}

/* The sensor back from a still. This takes some 0.4 s, so it waits until someone needs it. The
 * startup tables set the brightness too, and the exposure goes on from where it was. */
static int view_mode(struct siecamera *c) {
	if (sensor == SENSOR_VIEW)
		return 0;
	int ret = program(c, 0, c->script->table_count - 1);
	if (!ret && c->exposure)
		ret = siecamera_exposure(c, c->exposure);
	if (!ret && c->script->id == 9 && sensor == SENSOR_FULL) {
		ret = control_exposure(c, false);
		if (!ret)
			ret = sensor_put(c, 0x00, exposure_before.gain);
		if (!ret)
			ret = sensor_put(c, 0x04, exposure_before.low);
		if (!ret)
			ret = sensor_put(c, 0x10, exposure_before.middle);
		if (!ret)
			ret = sensor_put(c, 0xa1, exposure_before.high);
		if (!ret)
			ret = control_exposure(c, true);
	}
	if (!ret)
		sensor = SENSOR_VIEW;
	return ret;
}

int hal_camera_bridge_exposure(struct siecamera *c, int level) {
	int ret = hal_w2182_bypass(false);
	if (!ret)
		ret = view_mode(c);
	if (!ret)
		ret = siecamera_exposure(c, level);
	hal_w2182_bypass(true);
	return ret;
}

/* Pack the second luma row and the two chroma rows as siecamera_frame_pair expects. A row pair is
 * made in rows, which stays in the cache, and copied out whole: a single store to the frame would
 * cost more than four words at once (doc/hardware-profiling.md). */
static int copy_frame(uint32_t base, unsigned w, unsigned h, uint8_t *frame, volatile bool *abort) {
	uint32_t *rows = malloc(4 * w);
	if (!rows)
		return -ENOMEM;
	w2182_burst(bus, true);
	for (unsigned p = 0; p < h / 2 && !*abort; p++, frame += 3 * w) {
		const uint32_t *y = rows, *cb = y + w / 4, *cr = cb + w / 8;
		uint32_t *packed = rows + w / 2;
		w2182_memory_read(bus, base + 2 * p * w, rows, w / 4);
		memcpy(frame, rows, w);
		w2182_memory_read(bus, base + (2 * p + 1) * w, rows, w / 4);
		w2182_memory_read(bus, base + w * h + p * w / 2, rows + w / 4, w / 8);
		w2182_memory_read(bus, base + w * h * 5 / 4 + p * w / 2, rows + w * 3 / 8, w / 8);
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
	w2182_burst(bus, false);
	free(rows);
	return *abort ? -ECANCELED : 0;
}

/* A picture left from before a pause would show the past. */
#define VIEW_OLD_US 500000u
/* The sensor's frame, 15 a second (doc/hw/s75-camera.md). */
#define VIEW_PERIOD_US 66400u

static void view_next(void) {
	if (view_set)
		w2182_view_again(bus);
	else
		w2182_view_start(bus);
	viewed_at = hal_time_us();
	viewing = true;
}

/* For the log, once each time the camera opens. */
static void check_view(const struct w2182_still *r, uint64_t copied, uint64_t start) {
	uint32_t *work = malloc(W2182_CHECK_WORDS * 4);
	if (!work)
		return;
	unsigned differs = w2182_memory_differs(bus, W2182_VIEW_BASE + 320 * 100, work);
	free(work);
	hal_log(differs ? HAL_LOG_ERR : HAL_LOG_INFO,
	        "camera: W2182 viewfinder: frame %lu ms, lines %lx output %lx errors %lx, read-out %lu ms, "
	        "%u of %u words differ",
	        (unsigned long)(r->us / 1000), (unsigned long)r->vip, (unsigned long)r->out,
	        (unsigned long)r->vip_errors, (unsigned long)((copied - start) / 1000), differs,
	        W2182_CHECK_WORDS);
}

/* The exposure has settled by then. */
#define INSPECTED_VIEW 10u

static void inspect_view(void) {
	uint32_t *work = malloc(W2182_CHECK_WORDS * 4);
	if (!work)
		return;
	struct w2182_view_check c;
	w2182_view_check(bus, work, &c);
	free(work);
	char places[16 * 6 + 1];
	size_t n = 0;
	for (unsigned i = 0; i < 16; i++)
		n += (size_t)snprintf(places + n, sizeof(places) - n, " %lu", (unsigned long)c.places[i]);
	hal_log(HAL_LOG_INFO,
	        "camera: W2182 viewfinder: %lu words changed when read again, lone bytes Y %lu Cb %lu "
	        "Cr %lu",
	        (unsigned long)c.changed, (unsigned long)c.lone[0], (unsigned long)c.lone[1],
	        (unsigned long)c.lone[2]);
	hal_log(HAL_LOG_INFO, "camera: W2182 viewfinder: lone bytes by place%s", places);
}

/* The memory is read only while the capture stands still, as for a photo; the next picture is
 * taken while this one is drawn. The stock never reads one during a capture. */
static int view_frame(uint8_t *frame, volatile bool *abort) {
	struct w2182_still r;
	int ret = -ETIMEDOUT;
	if (viewing && hal_time_us() - viewed_at > VIEW_OLD_US)
		view_stop();
	for (unsigned i = 0; i < 2 && ret == -ETIMEDOUT; i++) {
		if (!viewing)
			view_next();
		ret = w2182_view_wait(bus, abort, &r);
		viewing = false;
		view_set = !ret;
		if (ret == -ETIMEDOUT)
			hal_log(HAL_LOG_ERR, "camera: W2182 no viewfinder frame, lines %lx output %lx errors %lx",
			        (unsigned long)r.vip, (unsigned long)r.out, (unsigned long)r.vip_errors);
	}
	if (ret)
		return ret;
	uint64_t start = hal_time_us();
	/* The picture may have waited here since soon after its start, while the last one was drawn or
	 * written to the card. It is the next whole frame, half a period away on average. */
	uint64_t latest = start - VIEW_PERIOD_US / 2, middle = viewed_at + VIEW_PERIOD_US;
	view_middle = r.us > 2000 || middle > latest ? latest : middle;
	ret = copy_frame(W2182_VIEW_BASE, 320, 240, frame, abort);
	if (!ret) {
		views++;
		if (views == 1)
			check_view(&r, hal_time_us(), start);
		else if (views == INSPECTED_VIEW)
			inspect_view();
		view_next();
	}
	return ret;
}

/* The OV9650's frames, in rows: 640x480 and full size. */
#define VIEW_ROWS  498u
#define STILL_ROWS 1050u

/* The viewfinder's exposure for the full size, by hand: the sensor's own control would take
 * several of its long frames. Longer rather than amplified, as far as a frame allows. */
static int carry_exposure(struct siecamera *c) {
	uint8_t gain, vref, high, middle, low;
	int ret = sensor_get(c, 0x00, &gain);
	if (!ret)
		ret = sensor_get(c, 0x03, &vref);
	if (!ret)
		ret = sensor_get(c, 0xa1, &high);
	if (!ret)
		ret = sensor_get(c, 0x10, &middle);
	if (!ret)
		ret = sensor_get(c, 0x04, &low);
	if (ret)
		return ret;
	exposure_before.gain = gain;
	exposure_before.low = low;
	exposure_before.middle = middle;
	exposure_before.high = high;
	uint32_t view = (high & 0x3fu) << 10 | (uint32_t)middle << 2 | (low & 3u);
	uint32_t rows = view * STILL_ROWS / VIEW_ROWS;
	unsigned before = gain;
	if (rows > STILL_ROWS) {
		uint32_t more = rows - STILL_ROWS;
		ret = sensor_put(c, 0x2d, more);
		if (!ret)
			ret = sensor_put(c, 0x2e, more >> 8);
		rows = STILL_ROWS;
	} else {
		if (!rows)
			rows = 1;
		for (unsigned bit = 0x40; bit >= 0x10; bit >>= 1) {
			if (rows <= STILL_ROWS / 2 && (gain & bit)) {
				rows *= 2;
				gain &= (uint8_t)~bit;
			}
		}
		if (rows <= STILL_ROWS / 2 && (gain & 15) > 10) {
			rows *= 2;
			gain &= 0xf0;
		}
	}
	if (!ret)
		ret = sensor_put(c, 0xa1, (high & 0xc0) | rows >> 10);
	if (!ret)
		ret = sensor_put(c, 0x04, (low & 0xfc) | (rows & 3));
	if (!ret)
		ret = sensor_put(c, 0x10, rows >> 2);
	if (!ret)
		ret = sensor_put(c, 0x00, gain);
	hal_log(HAL_LOG_INFO, "camera: exposure %lu rows gain %x:%x, still %lu gain %x (%d)",
	        (unsigned long)view, vref >> 6, before, (unsigned long)rows, gain, ret);
	return ret;
}

/* The sensor at full size, past the frames that began before. A second still without a viewfinder
 * between them keeps the exposure of the first. */
static int still_mode(struct siecamera *c, const volatile bool *abort) {
	if (sensor == SENSOR_FULL)
		return 0;
	bool omni = c->script->id == 9;
	unsigned count = c->script->table_count;
	int ret = view_mode(c);
	sensor = SENSOR_CHANGING;
	if (!ret && omni)
		ret = sensor_get(c, 0x13, &exposure_before.control);
	if (!ret && omni)
		ret = control_exposure(c, false);
	if (!ret)
		ret = program(c, count - 1, count);
	if (!ret && omni)
		ret = carry_exposure(c);
	/* By the clock: each sleep takes up to a tick longer than asked. */
	uint64_t from = hal_time_us();
	uint32_t wait = W2182_FRAMES_MS(omni ? 120 : 28) * 1000u;
	while (!ret && hal_time_us() - from < wait) {
		hal_msleep(10);
		if (*abort)
			ret = -ECANCELED;
	}
	if (!ret)
		sensor = SENSOR_FULL;
	return ret;
}

static int still_frame(struct siecamera *c, unsigned w, unsigned h, volatile bool *abort) {
	int ret = still_mode(c, abort);
	if (ret)
		return ret;
	for (unsigned i = 0; i < 2; i++) {
		struct w2182_still r;
		w2182_still_start(bus, w, h);
		ret = w2182_still_wait(bus, w, h, abort, &r);
		hal_log(ret ? HAL_LOG_ERR : HAL_LOG_INFO,
		        "camera: W2182 still %ux%u: %lu ms, lines %lx output %lx errors %lx memory %lx, "
		        "marks left %lx (%d)",
		        w, h, (unsigned long)(r.us / 1000), (unsigned long)r.vip, (unsigned long)r.out,
		        (unsigned long)r.vip_errors, (unsigned long)r.memory, (unsigned long)r.marks, ret);
		if (ret != -EIO && ret != -ETIMEDOUT)
			break;
	}
	check_memory("after still", false);
	return ret;
}

uint64_t hal_camera_bridge_view_time(void) {
	return view_middle;
}

int hal_camera_bridge_capture(struct siecamera *c, const struct siecamera_geometry *g,
        uint8_t *frame, volatile bool *abort) {
	int ret = hal_w2182_bypass(false);
	if (ret) {
		hal_w2182_bypass(true);
		return ret;
	}
	if (g->width == 320) {
		ret = view_mode(c);
		if (!ret)
			ret = view_frame(frame, abort);
	} else {
		view_stop();
		ret = still_frame(c, g->width, g->height, abort);
		uint64_t start = hal_time_us();
		if (!ret) {
			ret = copy_frame(W2182_STILL_BASE, g->width, g->height, frame, abort);
			hal_log(HAL_LOG_INFO, "camera: W2182 read-out %lu ms",
			        (unsigned long)((hal_time_us() - start) / 1000));
		}
	}
	hal_w2182_bypass(true);
	return ret;
}

/* n bytes of the stream into buf, through the cache as copy_frame does. Returns how many words
 * differ from what buf held. */
static int read_stream(uint8_t *buf, uint32_t n, uint32_t *differ) {
	uint32_t *part = malloc(4096);
	if (!part)
		return -ENOMEM;
	*differ = 0;
	w2182_burst(bus, true);
	for (uint32_t at = 0; at < n; at += 4096) {
		uint32_t size = n - at < 4096 ? n - at : 4096;
		w2182_memory_read(bus, W2182_JPEG_BASE + at, part, size / 4);
		const uint32_t *before = (const uint32_t *)(const void *)(buf + at);
		for (uint32_t i = 0; i < size / 4; i++)
			*differ += part[i] != before[i];
		memcpy(buf + at, part, size);
	}
	w2182_burst(bus, false);
	free(part);
	return 0;
}

static void log_bytes(const char *what, const uint8_t *p) {
	char line[16 * 2 + 1];
	for (unsigned i = 0; i < 16; i++)
		snprintf(line + i * 2, 3, "%02x", p[i]);
	hal_log(HAL_LOG_ERR, "camera: W2182 JPEG %s %s", what, line);
}

static int encode(const struct siecamera_geometry *g, const uint8_t reciprocals[128],
        uint8_t **data, size_t *size, volatile bool *abort) {
	struct w2182_jpeg r;
	int ret = w2182_jpeg_encode(bus, g->width, g->height, reciprocals, abort, &r);
	hal_log(ret ? HAL_LOG_ERR : HAL_LOG_INFO,
	        "camera: W2182 JPEG: %lu bytes in %lu ms, input %lx output %lx (%d)",
	        (unsigned long)r.bytes, (unsigned long)(r.us / 1000), (unsigned long)r.in,
	        (unsigned long)r.out, ret);
	if (ret)
		return ret == -ECANCELED ? ret : -ENOTSUP;
	uint32_t n = r.bytes + W2182_JPEG_MARGIN;
	uint8_t *buf = hal_dma_alloc(n + 2);
	if (!buf)
		return -ENOMEM;
	struct w2182_jpeg_check c;
	/* The data are still in the bridge: a second look costs far less than a second still. */
	for (unsigned look = 0; look < 2; look++) {
		uint64_t start = hal_time_us();
		uint32_t differ;
		ret = read_stream(buf, n, &differ);
		if (ret)
			break;
		uint64_t copied = hal_time_us();
		ret = w2182_jpeg_check(buf, n, g->width, g->height, &c);
		if (ret == -ENOMEM)
			break;
		hal_log(ret ? HAL_LOG_ERR : HAL_LOG_INFO,
		        "camera: W2182 JPEG read-out %lu ms, check %lu ms, %s: %lu of %lu blocks to byte %lu",
		        (unsigned long)((copied - start) / 1000),
		        (unsigned long)((hal_time_us() - copied) / 1000), ret ? "damaged" : "whole",
		        (unsigned long)c.blocks, (unsigned long)c.wanted, (unsigned long)c.end);
		if (look)
			hal_log(HAL_LOG_WARN, "camera: W2182 JPEG read again, %lu words differ",
			        (unsigned long)differ);
		if (!ret)
			break;
		hal_log(HAL_LOG_ERR,
		        "camera: W2182 JPEG: %lu markers, first ff%02x at %lu, %lu ff00, count now %lu",
		        (unsigned long)c.markers, c.marker, (unsigned long)c.marker_at,
		        (unsigned long)c.stuffed, (unsigned long)(rd(0xc20) & 0xfffff) * 4);
		log_bytes("begins", buf);
		log_bytes("ends", buf + (r.bytes > 16 ? r.bytes - 16 : 0));
		if (*abort) {
			ret = -ECANCELED;
			break;
		}
	}
	if (ret && ret != -EBADMSG) {
		hal_dma_free(buf);
		return ret;
	}
	if (!ret) {
		buf[c.end] = 0xff;
		buf[c.end + 1] = 0xd9;
		n = c.end + 2;
	}
	*data = buf;
	*size = n;
	return ret;
}

int hal_camera_bridge_jpeg(struct siecamera *c, const struct siecamera_geometry *g,
        const uint8_t reciprocals[128], uint8_t **data, size_t *size, volatile bool *abort) {
	int ret = hal_w2182_bypass(false);
	if (!ret) {
		view_stop();
		ret = still_frame(c, g->width, g->height, abort);
		if (!ret)
			ret = encode(g, reciprocals, data, size, abort);
	}
	hal_w2182_bypass(true);
	return ret;
}
#endif
