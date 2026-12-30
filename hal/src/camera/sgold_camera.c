/* SPDX-License-Identifier: MIT */
/*
 * siecamera's port on the display bridges of the SGOLD phones: register, memory and FIFO transfers
 * as the stocks make them, the frame line, and which sensors this phone's stock looks for.
 * Evidence: doc/hw/sgold-camera-s1d13716.md, sgold-camera-s1d13732.md, sgold-camera-sensors.md.
 */
#define FW89_REGS_PMB8875
#include <errno.h>
#include <string.h>
#include <board.h>
#include <pmb887x.h>
#include <siecamera_epson.h>
#include <hal/camera.h>
#include <hal/clk32.h>
#include <hal/gpio.h>
#include <hal/os.h>
#include <hal/sgold.h>
#include <hal/stm.h>
#include "../dif/sgold_bridge.h"
#include "../dif/sgold_pixels.h"
#if __has_include("fw89_sgold_camera.h")
#define FW89_SGOLD_CAMERA_IMPLEMENTATION
#include "fw89_sgold_camera.h"
#endif

#define TICKS_MS(n)  ((n) * 4615u / 1000u + 1u)
#define FRAME_PIN    GPIO_I2S3_CLK
#define FRAME_WAIT   1000u /* ms; the stock waits without a limit */
#define FRAME_SLICE  100u  /* an abort is seen after this */
#define FRAME_FRESH  8000u /* us: a later reader could be passed by the sensor */
#define BLIND_MS     150u  /* two frames at 15 a second, for a phone whose line doesn't move */
#define DMA_LEAST    32u /* less than the pattern, which tries it */
#define ERRORS_SHOWN 8u
#define MEMORY       0x28u
#define FIFO         0x9a6u

#define PATTERN      64u /* words */

/* S1D13732 camera status (0116). The start request precedes the busy
 * flag by up to one sensor period. */
#define CAPTURE_RUNNING 0x0cu
#define CAPTURE_MS      400u

static struct {
	hal_sem_t frame;
	bool sem_ready, held, still, tested, dma, slow, blind;
	bool single, reported;
	uint16_t events, capture_events;
	uint32_t fifo_bytes;
	int line;
	uint32_t pin;
	volatile uint32_t edge_us, frames, shortest_us;
	volatile bool waiting; /* the edges come all the time, a post only for a wait */
	volatile bool *abort;
	unsigned errors;
} port;

static bool wide(void) {
	return fw89_board()->bridge_wide;
}

/* --- Transfers ------------------------------------------------------------------------------- */

static bool put(bool data, uint16_t word) {
	if (!port.held)
		return false;
	sgold_bridge_select(data);
	bool ok = sgold_bridge_exchange(word, NULL);
	sgold_bridge_release();
	return ok;
}

static bool narrow_index(uint16_t reg) {
	return put(false, 0x40) && put(true, reg & 0xff) && put(true, reg >> 8);
}

static uint16_t read_reg(void *ctx, uint16_t reg) {
	uint16_t value = 0;

	(void)ctx;
	if (wide()) {
		if (port.held)
			hal_s66_bridge_read(reg, &value);
	} else if (narrow_index(reg) && put(false, 0xc0)) {
		sgold_bridge_select(true);
		sgold_bridge_exchange(0, &value);
		sgold_bridge_release();
	}
	return value;
}

static void write_reg(void *ctx, uint16_t reg, uint16_t value) {
	(void)ctx;
	if (!port.held)
		return;
	if (port.still && reg == 0x98a && !value && fw89_board()->phone == FW89_PHONE_S66) {
		/* The codec reset clears the evidence of a header-only capture. */
		uint16_t status = read_reg(NULL, 0x116), flags = read_reg(NULL, 0x982);
		uint32_t length = read_reg(NULL, 0x9b4);
		length |= (uint32_t)read_reg(NULL, 0x9b6) << 16;
		hal_log(HAL_LOG_INFO, "camera: JPEG 0116=%04x 0982=%04x length=%lu FIFO=%lu",
		        status, flags, (unsigned long)length, (unsigned long)port.fifo_bytes);
	}
	if (wide())
		hal_s66_bridge_write(reg, value);
	else if (narrow_index(reg) && put(false, 0x80))
		put(true, value & 0xff);
}

/* The words of a transfer after its command, the select low. */
static bool receive(void *data, uint32_t n) {
	uint16_t v;

	if (port.dma && n >= DMA_LEAST) {
		if (sgold_dif_receive(data, n, wide()))
			return true;
		port.dma = false;
		hal_log(HAL_LOG_WARN, "camera: DMA stopped, the CPU reads from now on");
		return false;
	}
	for (uint32_t i = 0; i < n; i++) {
		if (port.slow && !sgold_bridge_exchange(0, NULL))
			return false;
		if (!sgold_bridge_exchange(0, &v))
			return false;
		if (wide())
			((uint16_t *)data)[i] = v;
		else
			((uint8_t *)data)[i] = (uint8_t)v;
	}
	return true;
}

/* n words through one register of the S1D13732; the last is clocked by 8000 with RS low. */
static bool wide_burst(uint16_t reg, uint16_t *data, uint32_t n) {
	bool ok = put(false, 0x4000) && put(true, reg);

	if (!ok)
		return false;
	sgold_bridge_select(true);
	if (!port.slow || n < 2)
		ok = ok && sgold_bridge_exchange(0, NULL);
	ok = ok && receive(data, n - 1);
	sgold_bridge_select(false);
	ok = ok && sgold_bridge_exchange(0x8000, &data[n - 1]);
	sgold_bridge_release();
	return ok;
}

static bool narrow_memory(uint32_t address, uint8_t *data, uint32_t n) {
	write_reg(NULL, 0x20, address & 0xff);
	write_reg(NULL, 0x21, address >> 8 & 0xff);
	write_reg(NULL, 0x22, (uint16_t)(address >> 16));
	bool ok = narrow_index(MEMORY) && put(false, 0xc0);
	if (!ok)
		return false;
	sgold_bridge_select(true);
	ok = ok && receive(data, n);
	sgold_bridge_release();
	return ok;
}

static bool read_memory(void *ctx, uint32_t address, void *data, uint32_t bytes) {
	(void)ctx;
	if (!bytes)
		return true;
	if (!wide())
		return narrow_memory(address, data, bytes);
	if (bytes & 1)
		return false;
	write_reg(NULL, 0x22, (uint16_t)(address | 1));
	write_reg(NULL, 0x24, (uint16_t)(address >> 16));
	return wide_burst(MEMORY, data, bytes / 2);
}

static bool read_fifo(void *ctx, void *data, uint32_t bytes) {
	(void)ctx;
	if (bytes && !wide_burst(FIFO, data, bytes / 2))
		return false;
	port.fifo_bytes += bytes;
	return true;
}

uint32_t hal_sgold_camera_fifo_bytes(void) {
	return port.fifo_bytes;
}

static bool write_wide_memory(uint32_t address, const uint8_t *data, unsigned bytes) {
	write_reg(NULL, 0x22, (uint16_t)address);
	write_reg(NULL, 0x24, (uint16_t)(address >> 16));
	if (!put(false, 0) || !put(true, MEMORY))
		return false;
	sgold_bridge_select(true);
	bool ok = true;
	for (unsigned i = 0; ok && i < bytes; i += 2)
		ok = sgold_bridge_exchange((uint16_t)(data[i] | data[i + 1] << 8), NULL);
	sgold_bridge_release();
	return ok;
}

static void write_pattern(const uint8_t *data) {
	if (wide()) {
		write_wide_memory(0, data, PATTERN * 2);
		return;
	}
	for (unsigned reg = 0x20; reg < 0x23; reg++)
		write_reg(NULL, (uint16_t)reg, 0);
	narrow_index(MEMORY);
	put(false, 0x80);
	sgold_bridge_select(true);
	for (unsigned i = 0; i < PATTERN * 2; i++)
		sgold_bridge_exchange(data[i], NULL);
	sgold_bridge_release();
}

/* The S66's stock writes a pattern to the chip's memory and reads it back to choose between its two
 * ways of reading (S66 A096FF80). FW89 also tries DMA with it, which no stock uses for the
 * camera on the DIF. */
static void test_memory(void) {
	static uint8_t back[2 * PATTERN] __attribute__((aligned(HAL_DCACHE_LINE)));
	uint8_t pattern[2 * PATTERN];
	bool cpu;

	if (port.tested)
		return;
	for (unsigned i = 0; i < sizeof(pattern); i++)
		pattern[i] = (uint8_t)(i * 37 + 11);
	port.slow = port.dma = false;
	write_pattern(pattern);
	cpu = read_memory(NULL, 0, back, sizeof(back)) && !memcmp(back, pattern, sizeof(back));
	if (!cpu && wide()) {
		port.slow = true;
		cpu = read_memory(NULL, 0, back, sizeof(back)) && !memcmp(back, pattern, sizeof(back));
	}
	if (cpu && !port.slow) {
		port.dma = true;
		memset(back, 0, sizeof(back));
		port.dma = read_memory(NULL, 0, back, sizeof(back)) && !memcmp(back, pattern, sizeof(back));
	}
	port.tested = cpu;
	hal_log(cpu ? HAL_LOG_INFO : HAL_LOG_WARN,
	        "camera: the bridge's memory %s, %02x%02x%02x%02x for %02x%02x%02x%02x, by %s",
	        cpu ? "reads back" : "DOESN'T READ BACK", back[0], back[1], back[2], back[3], pattern[0],
	        pattern[1], pattern[2], pattern[3],
	        port.dma ? "DMA" : port.slow ? "the CPU, slow" : "the CPU");
}

/* --- Waits ------------------------------------------------------------------------------------ */

static void on_frame(unsigned line, void *arg) {
	uint32_t now = (uint32_t)hal_time_us(), span = now - port.edge_us;

	(void)line;
	(void)arg;
	if (port.frames && span > 5000 && (!port.shortest_us || span < port.shortest_us))
		port.shortest_us = span;
	port.edge_us = now;
	port.frames++;
	if (port.waiting) {
		port.waiting = false;
		hal_sem_post(&port.frame);
	}
}

static void lend(void) {
	if (port.held)
		hal_s66_bridge_end();
	port.held = false;
}

static void take(void) {
	port.held = hal_sgold_bridge_begin();
	if (!port.held)
		hal_log(HAL_LOG_ERR, "camera: the bridge doesn't answer");
}

/* An open still keeps the bridge: the encoder's FIFO has to be emptied as it fills. */
static void sleep_ticks(void *ctx, unsigned ticks) {
	(void)ctx;
	if (port.still && ticks <= 1) {
		hal_msleep(TICKS_MS(ticks));
		return;
	}
	lend();
	hal_msleep(TICKS_MS(ticks));
	take();
}

static bool aborted(void) {
	return port.abort && *port.abort;
}

static bool edge(void) {
	uint32_t before = port.frames;

	for (unsigned ms = 0; ms < FRAME_WAIT && port.frames == before && !aborted(); ms += FRAME_SLICE) {
		port.waiting = true;
		/* The edge may have come just before. A post that this wait misses ends the next one early,
		 * which the count of frames then sees. */
		if (port.frames == before)
			hal_sem_timedwait(&port.frame, FRAME_SLICE);
	}
	port.waiting = false;
	return port.frames != before;
}

/* Change frame mode only with the camera clock gated, after the previous
 * exposure has stopped (S1D13732 BSP camera test, frame_configure). */
static bool s66_single(void) {
	write_reg(NULL, 0x114, 8);
	uint32_t start = hal_stm_us();
	while (read_reg(NULL, 0x116) & CAPTURE_RUNNING) {
		if (aborted() || hal_stm_us() - start >= CAPTURE_MS * 1000u) {
			hal_log(HAL_LOG_WARN, "camera: capture did not stop, 0116=%04x", read_reg(NULL, 0x116));
			return false;
		}
		hal_msleep(2);
	}
	/* Once in single mode, keep the sensor's master clock running between
	 * pictures. Only a change of frame mode needs a clock gate. */
	if (read_reg(NULL, 0x112) != 0x40) {
		uint16_t mode = read_reg(NULL, 0x110);
		write_reg(NULL, 0x110, mode & ~1u);
		write_reg(NULL, 0x112, 0x40);
		write_reg(NULL, 0x110, mode | 1);
	}
	write_reg(NULL, 0x114, 2);
	write_reg(NULL, 0x114, 8);
	return true;
}

static void single_start(void) {
	port.capture_events = read_reg(NULL, 0xa08);
	write_reg(NULL, 0xa08, port.capture_events | 8);
	write_reg(NULL, 0xa06, 9); /* clear both write-complete and overflow */
	write_reg(NULL, 0x114, 4);
}

/* With no edge to time the read, continuous capture can overwrite the
 * single RGB buffer while the DIF is still reading it. */
bool hal_sgold_camera_prepare_frame(void) {
	if (!wide() || !port.blind || !port.held)
		return port.held;
	if (fw89_board()->phone == FW89_PHONE_S66) {
		if (!s66_single())
			return false;
		/* Restart the converter and scaler at the beginning of the same
		   RGB buffer each time, as at viewfinder start. */
		uint16_t yrc = read_reg(NULL, 0x240) & ~0x4000u;
		write_reg(NULL, 0x240, yrc | 0x4000);
		write_reg(NULL, 0x240, yrc);
		write_reg(NULL, 0x940, read_reg(NULL, 0x940) | 0x81);
		write_reg(NULL, 0x100, 1);
	} else {
		write_reg(NULL, 0x114, 8);
		write_reg(NULL, 0x112, read_reg(NULL, 0x112) | 0x40);
	}
	single_start();
	port.single = true;
	return true;
}

static bool s66_picture_ready(void) {
	/* Stay out of panel bypass between START and the last memory write.
	   The debug flag alone can still be set from the preceding STOP. */
	uint32_t start = hal_stm_us();
	uint16_t status, flags;
	bool running = false, complete = false;
	do {
		status = read_reg(NULL, 0x116);
		flags = read_reg(NULL, 0xa06);
		running |= (status & CAPTURE_RUNNING) != 0;
		complete = !(status & CAPTURE_RUNNING) &&
		           (running || ((flags & 8) && hal_stm_us() - start >= BLIND_MS * 1000u));
		if (complete)
			break;
		hal_msleep(2);
	} while (!aborted() && hal_stm_us() - start < CAPTURE_MS * 1000u);
	write_reg(NULL, 0xa08, port.capture_events);
	bool ok = complete && !(flags & 1);
	if (!port.reported || !ok) {
		hal_log(ok ? HAL_LOG_INFO : HAL_LOG_WARN,
		        "camera: single 0116=%04x 0a06=%04x active=%d in %lu us", status, flags,
		        running, (unsigned long)(hal_stm_us() - start));
		port.reported = true;
	}
	return ok && !aborted();
}

bool hal_sgold_camera_raw_view(void) {
	if (!port.blind || fw89_board()->phone != FW89_PHONE_S66)
		return false;
	const struct siecamera_epson *c = hal_sgold_camera();
	return c && c->sensor && c->sensor->id == 7;
}

bool hal_sgold_camera_poll(void) {
	bool before = port.blind;

	port.blind = true;
	if (hal_sgold_camera_raw_view())
		return true;
	port.blind = before;
	return false;
}

/* BSP camera test, test_view: an immediate scaler update while the converter
 * is reset. Bypass conversion and reprogram the write pointer for each shot.
 * 2000 + 320*240*2 stays below the JPEG FIFO at 30000. */
bool hal_sgold_camera_yuyv(const struct siecamera_epson_window *w, uint16_t *pixels, uint32_t bytes) {
	static const uint8_t marker[] = {0x00, 0xff, 0xff, 0x00, 0x55, 0xaa, 0xaa, 0x55};
	if (!port.held || !hal_sgold_camera_raw_view() || !w->reduce ||
	        bytes < 2 * sizeof(marker) ||
	        w->width % w->reduce || w->height % w->reduce || bytes > 320u * 240u * 2 ||
	        bytes != 2u * (w->width / w->reduce) * (w->height / w->reduce) ||
	        aborted() || !s66_single())
		return false;
	write_reg(NULL, 0x240, 0xc100);
	/* A capture-complete event can arrive without a write to the view
	 * buffer after JPEG mode. Check both ends of the requested frame. */
	uint32_t tail = bytes - sizeof(marker);
	if (!write_wide_memory(0x2000, marker, sizeof(marker)) ||
	        !write_wide_memory(0x2000 + tail, marker, sizeof(marker)))
		return false;
	write_reg(NULL, 0x930, 0);
	write_reg(NULL, 0x940, 5);
	write_reg(NULL, 0x944, w->left);
	write_reg(NULL, 0x946, w->top);
	write_reg(NULL, 0x948, w->left + w->width - 1);
	write_reg(NULL, 0x94a, w->top + w->height - 1);
	write_reg(NULL, 0x94c, w->reduce * 0x101);
	write_reg(NULL, 0x94e, w->reduce > 1);
	write_reg(NULL, 0x242, 0x2000);
	write_reg(NULL, 0x244, 0);
	write_reg(NULL, 0x240, 0x8100);
	write_reg(NULL, 0x940, 0x85);
	single_start();
	if (!s66_picture_ready() || !read_memory(NULL, 0x2000, pixels, bytes))
		return false;
	if (!memcmp(pixels, marker, sizeof(marker)) ||
	        !memcmp((uint8_t *)pixels + tail, marker, sizeof(marker))) {
		hal_log(HAL_LOG_WARN, "camera: incomplete YUYV frame (%lu bytes)", (unsigned long)bytes);
		return false;
	}
	return true;
}

static bool wait_frame(void *ctx) {
	bool ok = true;

	(void)ctx;
	if (port.single) {
		port.single = false;
		if (fw89_board()->phone == FW89_PHONE_S66)
			return s66_picture_ready();
		/* Some revisions also leave the frame latch quiet. In that case
		 * give the sensor the full two periods before reading. */
		for (unsigned ms = 0; ms < BLIND_MS && !aborted() && port.held; ms += 5) {
			lend();
			hal_msleep(5);
			take();
			if (read_reg(NULL, 0xa06) & 8)
				break;
		}
		write_reg(NULL, 0xa08, port.capture_events);
		return !aborted() && port.held;
	}
	if (port.still && port.blind && fw89_board()->phone == FW89_PHONE_S66) {
		if (hal_sgold_camera_raw_view()) {
			/* Codec setup has finished. Route the sensor to the capture
			 * scaler immediately, with no reduction at native size. */
			write_reg(NULL, 0x930, 0);
			write_reg(NULL, 0x960, 5);
			write_reg(NULL, 0x96e, read_reg(NULL, 0x96c) != 0x101);
			write_reg(NULL, 0x960, 0x85);
		}
		/* The bridge sees VSYNC even if GPIO39 is silent. Keep it selected
		 * from codec setup through START. A narrow pulse can fall between
		 * polls, so retain the two-period fallback. */
		uint32_t start = hal_stm_us();
		bool low = false;
		while (!aborted() && hal_stm_us() - start < BLIND_MS * 1000u) {
			if (!(read_reg(NULL, 0x116) & 0x40))
				low = true;
			else if (low)
				return true;
			hal_msleep(1);
		}
		return !aborted();
	}
	lend();
	for (unsigned tries = 0; ok && tries < 3; tries++) {
		if (port.blind) {
			hal_msleep(BLIND_MS);
			ok = !aborted();
			break;
		}
		ok = edge();
		if (!ok && !aborted() && !port.frames) {
			port.blind = ok = true;
			hal_log(HAL_LOG_WARN, "camera: no edge on GPIO%u in %u ms, pictures are taken by time",
			        FRAME_PIN, FRAME_WAIT);
		} else if (!ok && !aborted()) {
			hal_log(HAL_LOG_WARN, "camera: the sensor's frames stopped after %lu",
			        (unsigned long)port.frames);
		}
		take();
		if (port.blind || (uint32_t)hal_time_us() - port.edge_us < FRAME_FRESH)
			break;
		lend();
	}
	if (!port.held)
		take();
	return ok && port.held;
}

static void bus_error(void *ctx, uint8_t device, uint16_t reg, uint16_t status) {
	(void)ctx;
	if (port.errors++ < ERRORS_SHOWN)
		hal_log(HAL_LOG_WARN, "camera: sensor %02x register %04x failed, status %04x", device, reg,
		        status);
}

/* --- The phone's sensors ----------------------------------------------------------------------- */

static const struct siecamera_epson_port transfers = {NULL, read_reg, write_reg, sleep_ticks,
        wait_frame, read_memory, read_fifo, bus_error};

#ifdef FW89_SGOLD_CAMERA_IMPLEMENTATION
static const struct fw89_sgold_phone *phone(void) {
	const unsigned n = sizeof(fw89_sgold_camera_phones) / sizeof(fw89_sgold_camera_phones[0]);

	for (unsigned i = 0; i < n; i++)
		if (!strcmp(fw89_sgold_camera_phones[i].name, fw89_board()->name))
			return &fw89_sgold_camera_phones[i];
	return NULL;
}
#endif

struct siecamera_epson *hal_sgold_camera(void) {
#ifdef FW89_SGOLD_CAMERA_IMPLEMENTATION
	/* Kept between sessions, as the driver wants it. */
	static struct siecamera_epson camera = {.port = &transfers,
	        .code = fw89_sgold_camera_code,
	        .code_size = sizeof(fw89_sgold_camera_code),
	        .select = fw89_sgold_camera_select};
	const struct fw89_sgold_phone *own = phone();

	if (!own || !own->count || fw89_board()->bridge == FW89_BRIDGE_NONE)
		return NULL;
	camera.chip = wide() ? SIECAMERA_S1D13732 : SIECAMERA_S1D13716;
	camera.old_bus = own->old_bus;
	return &camera;
#else
	return NULL;
#endif
}

bool hal_sgold_camera_size(unsigned *width, unsigned *height) {
#ifdef FW89_SGOLD_CAMERA_IMPLEMENTATION
	const struct siecamera_epson *c = hal_sgold_camera();

	if (!c)
		return false;
	const struct siecamera_script_sensor *s =
	        c->sensor ? c->sensor : &fw89_sgold_camera_sensors[phone()->sensors[0]];
	*width = s->width;
	*height = s->height;
	return true;
#else
	(void)width;
	(void)height;
	return false;
#endif
}

/* --- Sessions ---------------------------------------------------------------------------------- */

static bool line_on(bool rising) {
	return hal_exti_attach((unsigned)port.line, rising ? HAL_EXTI_RISING : HAL_EXTI_FALLING,
	               HAL_IRQ_PRIO_DEFAULT, on_frame, NULL) == 0;
}

static void frame_line(void) {
	unsigned alt = 0;

	if (!port.sem_ready)
		hal_sem_init(&port.frame, 0);
	port.sem_ready = true;
	port.frames = port.shortest_us = 0;
	port.single = port.reported = false;
	port.errors = 0;
	port.line = hal_gpio_exti_line(FRAME_PIN, &alt);
	port.pin = hal_gpio_get_config(FRAME_PIN);
	hal_gpio_config(FRAME_PIN, HAL_GPIO_IN_ALT(alt));
	port.blind = port.line < 0 || !line_on(false);
	if (!port.blind)
		hal_exti_enable((unsigned)port.line);
}

static void frame_line_off(void) {
	if (port.line >= 0)
		hal_exti_detach((unsigned)port.line);
	hal_gpio_config(FRAME_PIN, port.pin);
}

bool hal_sgold_camera_still_edge(bool still) {
	port.still = still && wide();
	if (!wide())
		return true;
	/* S66 A12E5C1C: mask the card and route encoder completion even
	 * when the sensor's GPIO cannot be used. */
	if (still) {
		port.fifo_bytes = 0;
		port.events = read_reg(NULL, 0xa02);
		if (port.blind && fw89_board()->phone == FW89_PHONE_S66 && !s66_single()) {
			port.still = false;
			return false;
		}
		/* The BSP observed lost pixels with short full-width lines.
		 * Slow the OV9640 for the still only, leaving the shared PLL alone. */
		if (hal_sgold_camera_raw_view())
			write_reg(NULL, 0x100, 3);
		write_reg(NULL, 0xa02, port.events & ~0x80u);
		write_reg(NULL, 0xa04, read_reg(NULL, 0xa04) & ~0x84u);
		write_reg(NULL, 0xa02, (port.events & ~0x80u) | 4);
	} else {
		if (hal_sgold_camera_raw_view())
			write_reg(NULL, 0x100, 1);
		write_reg(NULL, 0xa02, port.events);
	}
	if (port.blind)
		return true;
	hal_exti_detach((unsigned)port.line);
	if (line_on(still))
		hal_exti_enable((unsigned)port.line);
	return true;
}

bool hal_sgold_camera_begin(void) {
	take();
	return port.held;
}

void hal_sgold_camera_end(void) {
	lend();
}

uint32_t hal_sgold_camera_frame_us(void) {
	return port.shortest_us;
}

static bool wake(struct siecamera_epson *c) {
	if (!wide()) {
		sgold_bridge_reset();
		return siecamera_epson_wake(c) == 0;
	}
	bool slept = !hal_bridge_awake();
	if (!hal_bridge_wake(HAL_BRIDGE_CAMERA))
		return false;
	if (slept)
		sleep_ticks(NULL, 50);
	return true;
}

static void sleep_bridge(struct siecamera_epson *c) {
	if (wide())
		hal_bridge_sleep(HAL_BRIDGE_CAMERA);
	else
		siecamera_epson_sleep(c);
}

static int start(struct siecamera_epson *c) {
#ifdef FW89_SGOLD_CAMERA_IMPLEMENTATION
	const struct fw89_sgold_phone *own = phone();
	uint16_t chip = read_reg(NULL, 0);

	if (!wake(c)) {
		hal_log(HAL_LOG_WARN, "camera: bridge %04x didn't wake up", chip);
		return -EIO;
	}
	test_memory();
	if (siecamera_epson_start(c, fw89_sgold_camera_sensors, own->sensors, own->count)) {
		hal_log(HAL_LOG_WARN, "camera: none of the %u sensors of this phone answers (bridge %04x)",
		        own->count, read_reg(NULL, 0));
		sleep_bridge(c);
		return -ENODEV;
	}
	hal_log(HAL_LOG_INFO, "camera: sensor %u, %ux%u, bridge %04x", c->sensor->id, c->sensor->width,
	        c->sensor->height, read_reg(NULL, 0));
	return 0;
#else
	(void)c;
	(void)wake;
	(void)test_memory;
	(void)sleep_bridge;
	return -ENODEV;
#endif
}

int hal_sgold_camera_open(volatile bool *abort) {
	struct siecamera_epson *c = hal_sgold_camera();
	int ret = -EIO;

	if (!c)
		return -ENODEV;
	port.abort = abort;
	port.still = false;
	frame_line();
	if (!wide())
		hal_clk32_request();
	if (hal_sgold_camera_begin()) {
		ret = start(c);
		hal_sgold_camera_end();
	}
	if (ret) {
		if (!wide())
			hal_clk32_release();
		frame_line_off();
	}
	return ret;
}

void hal_sgold_camera_close(void) {
	struct siecamera_epson *c = hal_sgold_camera();

	port.abort = NULL;
	if (hal_sgold_camera_begin()) {
		siecamera_epson_stop(c);
		sleep_bridge(c);
		hal_sgold_camera_end();
	}
	if (!wide())
		hal_clk32_release();
	frame_line_off();
	hal_log(HAL_LOG_INFO, "camera: off, %lu frames, %u bus errors", (unsigned long)port.frames,
	        port.errors);
}
