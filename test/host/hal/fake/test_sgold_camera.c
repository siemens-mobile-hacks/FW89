/* SPDX-License-Identifier: MIT */
/* The SGOLD camera from platform/camera.h down to the words on the DIF (hal/src/camera/
 * sgold_camera.c, hal/src/dif/sgold_display.c, sgold_bridge.c, siecamera's Epson driver) against a
 * modelled bridge of either kind with a made-up sensor behind it. The model takes only the words
 * of doc/hw/sgold-camera-s1d13716.md and sgold-camera-s1d13732.md, "Transport". */
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../../../hal/src/dif/sgold_display.c"
#define put camera_put
#define wide camera_wide
#define wake camera_wake
#include "../../../../hal/src/camera/sgold_camera.c"
#undef put
#undef wide
#undef wake
#include <platform/camera.h>
#include <platform/cpu.h>
#include "../../lib/check.h"

#define FRAME_US 66000u
#define MEMORY_BYTES 0x70000u
#define ANSWERS 0x55

static uint32_t gpio[256], dif[64], other;
static uint16_t reg[0x3000];
static uint8_t memory[MEMORY_BYTES], sensor[256], file[3000];
static uint64_t now;
static int locked, clock_on;
static bool dma_fails, no_line, frozen, too_large, endless, missing, deaf_memory;
static bool missed_end, truncated, red_patch, lost_tail;
static bool skip_frame, noisy_large;
static uint64_t picture_due;
static unsigned vsync_reads;
static bool scaler_reset, converter_reset;
static unsigned dma_words, stills, cpu_level;
static unsigned file_left, file_size;
static hal_exti_handler_t frame_fn;
static bool line_enabled;
static enum hal_exti_edge line_edge, still_edge;
static uint32_t pin39;
static char last_log[400];
static unsigned warnings;

static bool big(void) {
	return fw89_board()->bridge_wide;
}

/* --- The bridge ---------------------------------------------------------------------------------- */

static void sensor_bus(uint16_t base, uint16_t command) {
	static uint8_t at, sent;
	static bool reading;
	uint16_t condition = reg[base + 4], byte = reg[base + 8];

	if (command & 2) {
		reg[base + 6] = missing ? 0xff : sensor[at++];
	} else if (condition == 3) {
		reading = byte & 1;
		sent = 0;
		reg[base] = (uint16_t)((reg[base] & ~3) | (byte >> 1 == 0x30 && !missing ? 0 : 2));
	} else if (condition != 5) {
		CHECK(!reading);
		if (!sent++)
			at = (uint8_t)byte;
		else
			sensor[at++] = (uint8_t)byte;
	}
}

/* What the sensor sees at a place of its picture. */
static uint16_t scene(unsigned x, unsigned y) {
	return (uint16_t)((x / 8 & 31) << 11 | (y / 8 & 63) << 5 | (x / 256 & 31));
}

static unsigned from(unsigned narrow_reg, unsigned wide_reg) {
	return big() ? reg[wide_reg] : reg[narrow_reg] | (unsigned)reg[narrow_reg + 1] << 8;
}

static void make_view(void) {
	unsigned left = from(0x204, 0x944), top = from(0x206, 0x946), right = from(0x208, 0x948),
	         bottom = from(0x20a, 0x94a), n = big() ? reg[0x94c] & 0x3f : reg[0x20c];
	uint32_t at = big() ? reg[0x242] | (uint32_t)(reg[0x244] & 7) << 16 : 0;

	CHECK(n && (right + 1 - left) % n == 0 && (bottom + 1 - top) % n == 0);
	CHECK(right < 640 && bottom < 480);
	bool raw = big() && reg[0x240] == 0x8100;
	if (raw) {
		if (skip_frame) {
			skip_frame = false;
			return;
		}
		CHECK_INT(reg[0x980], 0);
		CHECK_INT(reg[0x930], 0);
		CHECK_INT(reg[0x940], 0x85);
		CHECK_INT(at, 0x2000);
	}
	for (unsigned y = top; n && y <= bottom; y += n)
		for (unsigned x = left; x <= right; x += n, at += 2) {
			if (raw && lost_tail && y + n > bottom)
				return;
			uint16_t p = raw ? (((x + y) & 255) << 8) | 0x80 : scene(x, y);
			if (raw && noisy_large && n == 2)
				p = (y / n) & 1 ? 0x1234 : 0xfedc;
			if (raw && red_patch && y == top && x < left + 2 * n)
				p = x == left ? 0x4c55 : 0x4cff;
			CHECK(at + 1 < MEMORY_BYTES);
			memory[at] = (uint8_t)(p & 0xff);
			memory[at + 1] = (uint8_t)(p >> 8);
		}
}

static void make_file(void) {
	unsigned w = (unsigned)reg[0x1012] << 8 | reg[0x1014], h = (unsigned)reg[0x100e] << 8 | reg[0x1010];
	const uint8_t head[] = {0xff, 0xd8, 0xff, 0xdb, 0, 3, 0, 0xff, 0xc0, 0, 17, 8, (uint8_t)(h >> 8),
	        (uint8_t)h, (uint8_t)(w >> 8), (uint8_t)w};

	for (unsigned i = 0; i < sizeof(file); i++)
		file[i] = (uint8_t)(i * 7 % 251);
	memcpy(file, head, sizeof(head));
	file[sizeof(file) - 2] = 0xff;
	file[sizeof(file) - 1] = 0xd9;
	stills++;
	if (!big()) {
		memcpy(memory, file, sizeof(file));
		reg[0x802] = 2;
		reg[0x81c] = sizeof(file) & 0xff;
		reg[0x81d] = sizeof(file) >> 8;
		reg[0x81e] = endless ? 0xff : 0;
		return;
	}
	still_edge = line_edge;
	CHECK_INT(reg[0xa02] & 0x84, 4);
	if (fw89_board_is(FW89_PHONE_S66) && no_line) {
		CHECK_INT(reg[0x100], 3);
		CHECK_INT(reg[0x930], 0);
		CHECK_INT(reg[0x960], 0x85);
		CHECK_INT(reg[0x96e], reg[0x96c] != 0x101);
	}
	file_left = file_size = truncated ? 584 : sizeof(file);
	reg[0x982] = too_large && reg[0xf04] != 0x8f ? 0x200 : 2;
	if (missed_end)
		reg[0x982] = 0;
	if (truncated)
		reg[0x982] = 0xc000;
	reg[0x9b4] = truncated ? 592 : sizeof(file);
}

static uint16_t reg_read(uint16_t r) {
	if (r == 0x116 && fw89_board_is(FW89_PHONE_S66) && (reg[0xa02] & 4) && !reg[0x98a]) {
		CHECK(locked);
		return ++vsync_reads == 3 ? 0x40 : 0;
	}
	if (r == 0x116 && picture_due) {
		if (now < picture_due || frozen)
			return now + FRAME_US > picture_due ? 8 : 4;
		picture_due = 0;
		make_view();
	}
	if (r == 0x9a8)
		return (uint16_t)((file_left + 3) / 4);
	return reg[r];
}

static void reg_write(uint16_t r, uint16_t v) {
	uint16_t bus = big() ? 0x180 : 0x80;

	CHECK(big() ? !(r & 1) : v < 0x100);
	if (r == 0x982 || r == 0xa06 || (!big() && (r == 0x802 || r == 0x804 || r == 0x300))) {
		reg[r] = (uint16_t)(reg[r] & ~v);
		return;
	}
	reg[r] = v;
	if (r == bus + 2)
		sensor_bus(bus, v);
	if (fw89_board_is(FW89_PHONE_S66)) {
		if (r == 0x112 && v == 0x40 && !reg[0x98a])
			CHECK(!(reg[0x110] & 1));
		if (r == 0x240 && (v & 0x4000))
			converter_reset = true;
		if (r == 0x940 && (v & 0x80))
			scaler_reset = true;
		if (r == 0x114 && v == 8)
			picture_due = 0;
	}
	if (big() && r == 0x114 && v == 8)
		reg[0xa06] |= 8;
	if (big() && r == 0x114 && v == 4 && (reg[0x112] & 0x40) && !reg[0x98a]) {
		/* An early debug event must not let the host read an unfinished frame. */
		if (fw89_board_is(FW89_PHONE_S66)) {
			CHECK(scaler_reset && converter_reset);
			scaler_reset = converter_reset = false;
			picture_due = now + 2 * FRAME_US;
		} else {
			make_view();
		}
		reg[0xa06] |= reg[0xa08] & 8;
		return;
	}
	if (big() ? r == 0x114 && v == 4 && reg[0x112] & 0x40 : r == 0x108 && (v & 0xf) == 2)
		make_file();
}

/* A word as the chip sees it: its register select, and whether the select stayed low since the last. */
static struct {
	uint16_t command, index;
	unsigned word;
	uint32_t at;
	bool selected, fresh;
} bus;

static bool viewing(void) {
	return big() ? reg[0x114] == 4 && !(reg[0x112] & 0x40) : (reg[0x108] & 7) == 6;
}

static uint32_t memory_at(void) {
	if (viewing() && bus.index == 0x28)
		make_view();
	return big() ? (uint32_t)(reg[0x22] & ~1u) | (uint32_t)reg[0x24] << 16
	             : reg[0x20] | (uint32_t)reg[0x21] << 8 | (uint32_t)reg[0x22] << 16;
}

static uint16_t next_data(void) {
	if (bus.index == 0x9a6 && big()) {
		uint16_t v = 0;
		for (unsigned i = 0; i < 2 && file_left; i++, file_left--)
			v |= (uint16_t)(file[file_size - file_left] << 8 * i);
		return v;
	}
	if (bus.index != 0x28)
		return reg_read(bus.index);
	CHECK(bus.at + 1 < MEMORY_BYTES);
	uint32_t at = bus.at % MEMORY_BYTES;
	bus.at += big() ? 2 : 1;
	return deaf_memory ? 0 : big() ? (uint16_t)(memory[at] | memory[at + 1] << 8) : memory[at];
}

static void data_in(uint16_t v) {
	if (bus.index != 0x28) {
		reg_write(bus.index, v);
		return;
	}
	memory[bus.at % MEMORY_BYTES] = (uint8_t)v;
	if (big())
		memory[bus.at % MEMORY_BYTES + 1] = (uint8_t)(v >> 8);
	bus.at += big() ? 2 : 1;
}

static uint16_t wide_word(bool data, uint16_t v) {
	if (!data && v != 0x8000) {
		CHECK(v == 0 || v == 0x4000);
		bus.command = v;
		bus.word = 0;
		return 0xdead;
	}
	if (!data) {
		CHECK(bus.command == 0x4000 && bus.word >= 2);
		return next_data();
	}
	if (!bus.word++) {
		bus.index = v;
		if (v == 0x28)
			bus.at = memory_at();
		return 0xdead;
	}
	if (bus.command == 0x4000)
		return bus.word == 2 ? 0xdead : next_data();
	data_in(v);
	return 0xdead;
}

static uint16_t narrow_word(bool data, uint16_t v) {
	CHECK(v < 0x100);
	if (!data) {
		CHECK(v == 0x40 || v == 0x80 || v == 0xc0);
		bus.command = v;
		bus.word = 0;
		if (v != 0x40 && bus.index == 0x28)
			bus.at = memory_at();
		return 0xde;
	}
	/* Only a memory transfer goes on under one select. */
	CHECK(bus.fresh || (bus.index == 0x28 && bus.command != 0x40));
	if (bus.command == 0x40)
		bus.index = (uint16_t)(bus.word++ ? bus.index | v << 8 : v);
	else if (bus.command == 0x80)
		data_in(v);
	else
		return next_data();
	return 0xde;
}

static bool chip_selected(void) {
	return gpio[8 + BRIDGE_CS] == LOW;
}

static uint32_t sent;
static bool pending;

static void settle(void) {
	bool low = chip_selected();

	if (pending) {
		pending = false;
		bool data = gpio[8 + RS] == HIGH;
		CHECK(low && locked);
		CHECK_INT(dif_con >> 16, big() ? 0xf : 0x7);
		dif[0x24 / 4] = (big() ? wide_word : narrow_word)(data, (uint16_t)sent);
		bus.fresh = false;
	}
	if (low && !bus.selected)
		bus.fresh = true;
	bus.selected = low;
}

volatile uint32_t *fake_mmio32(uint32_t addr) {
	settle();
	if (addr == (uint32_t)DIF_BASE + 0x20) {
		pending = true;
		return &sent;
	}
	if (addr - DIF_BASE < sizeof(dif))
		return &dif[(addr - DIF_BASE) / 4];
	if (addr - GPIO_BASE < sizeof(gpio))
		return &gpio[(addr - GPIO_BASE) / 4];
	return &other;
}

/* --- The rest of the phone -------------------------------------------------------------------------- */

static void passes(uint32_t us) {
	while (us) {
		uint32_t left = FRAME_US - (uint32_t)(now % FRAME_US), step = us < left ? us : left;
		now += step;
		us -= step;
		if (step == left && frame_fn && line_enabled && !no_line && !frozen)
			frame_fn(1, NULL);
	}
}

/* While the camera waits the screen can draw: nobody has the bus, the panel its bypass. */
static void check_lent(void) {
	CHECK_INT(locked, 0);
	settle();
	CHECK_INT(gpio[8 + PANEL_CS], LOW);
	if (big())
		CHECK(reg[0x14] & 0x1000);
}

bool hal_sgold_generic(void) {
	return false;
}
void hal_sgold_generic_bridge(uint8_t bridge, bool on_wide, uint8_t fitted) {
	(void)bridge, (void)on_wide, (void)fitted;
}
uint32_t hal_stm_us(void) {
	passes(1);
	return (uint32_t)now;
}
uint64_t hal_time_us(void) {
	return now += 1;
}
void hal_msleep(uint32_t ms) {
	if (!locked)
		check_lent();
	passes(ms * 1000);
}
hal_irqstate_t hal_irq_save(void) {
	return 0;
}
void hal_irq_restore(hal_irqstate_t state) {
	(void)state;
}
void hal_mutex_init(hal_mutex_t *m) {
	(void)m;
}
void hal_mutex_lock(hal_mutex_t *m) {
	if (m == &bridge_mutex)
		CHECK_INT(locked++, 0);
}
void hal_mutex_unlock(hal_mutex_t *m) {
	if (m == &bridge_mutex)
		CHECK_INT(--locked, 0);
}
static unsigned posts;
void hal_sem_init(hal_sem_t *s, unsigned value) {
	(void)s;
	posts = value;
}
void hal_sem_post(hal_sem_t *s) {
	(void)s;
	posts++;
}
bool hal_sem_timedwait(hal_sem_t *s, uint32_t ms) {
	(void)s;
	check_lent();
	for (uint32_t i = 0; i < ms && !posts; i++)
		passes(1000);
	if (!posts)
		return false;
	posts--;
	return true;
}
void *hal_dma_alloc(size_t size) {
	return aligned_alloc(32, (size + 31) & ~(size_t)31);
}
void hal_dma_free(void *p) {
	free(p);
}
void hal_log(enum hal_log_level level, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(last_log, sizeof(last_log), fmt, ap);
	va_end(ap);
	if (level <= HAL_LOG_WARN)
		warnings++;
	if (getenv("SHOW_LOG"))
		puts(last_log);
}
void hal_clk32_request(void) {
	clock_on++;
}
void hal_clk32_release(void) {
	clock_on--;
}
void cpu_request(enum cpu_client client, enum cpu_level level) {
	CHECK_INT(client, CPU_CLIENT_CAMERA);
	cpu_level = level;
}
int hal_gpio_exti_line(unsigned pin, unsigned *alt) {
	CHECK_INT(pin, 39);
	*alt = 2;
	return 1;
}
uint32_t hal_gpio_get_config(unsigned pin) {
	CHECK_INT(pin, 39);
	return pin39;
}
void hal_gpio_config(unsigned pin, uint32_t config) {
	CHECK_INT(pin, 39);
	pin39 = config;
}
int hal_exti_attach(unsigned line, enum hal_exti_edge edge, int prio, hal_exti_handler_t fn, void *arg) {
	(void)prio, (void)arg;
	CHECK_INT(line, 1);
	CHECK_INT(pin39, 3); /* the stocks' register value */
	frame_fn = fn;
	line_edge = edge;
	line_enabled = false;
	return 0;
}
void hal_exti_detach(unsigned line) {
	CHECK_INT(line, 1);
	frame_fn = NULL;
}
void hal_exti_enable(unsigned line) {
	CHECK_INT(line, 1);
	line_enabled = true;
}
bool sgold_pixels_init(void) {
	return true;
}
int sgold_pixels_send(const uint16_t *px, size_t n, sgold_pixels_close_fn close, hal_dif_done_fn done,
        void *arg) {
	(void)px, (void)n, (void)close, (void)done, (void)arg;
	return 0;
}
bool sgold_pixels_rows(const uint16_t *px, unsigned stride, unsigned w, unsigned h) {
	(void)px, (void)stride, (void)w, (void)h;
	return true;
}
void sgold_pixels_wait(void) {
}
bool sgold_pixels_cancel(void) {
	return false;
}
bool sgold_dif_idle(void) {
	return true;
}
bool sgold_dif_receive(void *data, size_t n, bool words) {
	CHECK_INT(words, big());
	dma_words += (unsigned)n;
	for (size_t i = 0; i < n; i++) {
		uint16_t v;
		sgold_bridge_exchange(0, &v);
		if (words)
			((uint16_t *)data)[i] = v;
		else
			((uint8_t *)data)[i] = (uint8_t)v;
	}
	return !dma_fails;
}

/* --- The tests -------------------------------------------------------------------------------------- */

static bool phone_is(const char *name) {
	for (unsigned i = 0; i < FW89_IMAGE_BOARDS; i++) {
		if (strcmp(fw89_boards[i].name, name))
			continue;
		fw89_board_set(&fw89_boards[i]);
		memset(reg, 0, sizeof(reg));
		memset(sensor, 0, sizeof(sensor));
		sensor[1] = ANSWERS;
		reg[0] = big() ? 0x6a : 0x68;
		reg[0x14] = big() ? 0x1200 : 0;
		memset(&port, 0, sizeof(port));
		memset(&bus, 0, sizeof(bus));
		dma_fails = no_line = frozen = too_large = endless = missing = deaf_memory = false;
		missed_end = truncated = red_patch = lost_tail = false;
		dma_words = stills = warnings = posts = 0;
		bridge_there = fw89_board()->bridge != FW89_BRIDGE_NONE;
		bridge_up = bridge_there && fw89_board()->card_bridge;
		bridge_mutex_ready = true;
		set_panel(board_code());
		serial_mode(false);
		GPIO_PIN(PANEL_CS) = LOW;
		GPIO_PIN(BRIDGE_CS) = HIGH;
		pin39 = 0x1234;
		return true;
	}
	return false;
}

static void closed_cleanly(void) {
	CHECK_INT(camera_close(), 0);
	CHECK_INT(locked, 0);
	CHECK_INT(clock_on, 0);
	CHECK_INT(pin39, 0x1234);
	CHECK(!frame_fn);
	CHECK_INT(cpu_level, CPU_LEVEL_6M5);
	CHECK(!(reg[big() ? 0x30c : 0x64] & 1));
}

/* The stock's windows: of a 640x480 view 128x96 pixels made of 5 to 1 each way, centred. A 352x288
 * sensor's whole picture is 11:9, and shown at that shape FW89 reads more of it. */
static void check_view(unsigned zoom) {
	static uint16_t rgb[132 * 108];
	bool cif = fw89_board_is(FW89_PHONE_C65);
	unsigned height = cif ? 108 : 99, n;

	CHECK_INT(camera_aim(0, zoom), 0);
	CHECK_INT(camera_view(rgb, 132, height), 0);
	n = big() ? reg[0x94c] & 0x3f : reg[0x20c];
	unsigned left = from(0x204, 0x944), top = from(0x206, 0x946),
	         w = (from(0x208, 0x948) + 1 - left) / n, h = (from(0x20a, 0x94a) + 1 - top) / n;
	if (!cif) {
		CHECK(n == 5 - zoom && w == 128 && h == 96);
		CHECK(left == zoom * 64 && top == zoom * 48);
	} else {
		CHECK(w * n >= 352 * (3 - zoom) / 3 - 2 * n && h * n >= 288 * (3 - zoom) / 3 - 2 * n);
		CHECK(w >= 116 && w * h * 2 <= 0x14000);
	}
	for (unsigned y = 0; y < height; y += 7)
		for (unsigned x = 0; x < 132; x += 5) {
			unsigned sx = left + (2 * x + 1) * w / 264 * n, sy = top + (2 * y + 1) * h / (2 * height) * n;
			unsigned luma = (sx + sy) & 255;
			unsigned expected = big() && reg[0x240] == 0x8100 ?
			        (luma >> 3) << 11 | (luma >> 2) << 5 | (luma >> 3) : scene(sx, sy);
			if (rgb[y * 132 + x] != expected) {
				CHECK_INT(rgb[y * 132 + x], expected);
				return;
			}
		}
}

struct got {
	size_t n;
	bool same;
};

static int take_file(void *ctx, const uint8_t *data, size_t n) {
	struct got *g = ctx;
	g->n = n;
	g->same = n >= sizeof(file) && !memcmp(data, file, sizeof(file));
	return 0;
}

static int take_raw(void *ctx, unsigned width, unsigned height, camera_pair_fn pair, void *pair_ctx) {
	uint8_t y0[320], y1[320], cb[160], cr[160];
	CHECK_INT(width, 320);
	CHECK_INT(height, 240);
	CHECK_INT(locked, 0);
	for (unsigned p = 0; p < 120; p++) {
		pair(pair_ctx, p, y0, y1, cb, cr);
		for (unsigned x = 0; x < 320; x++) {
			if (p == 0 && x < 2) {
				CHECK_INT(y0[x], 76);
				CHECK_INT(y1[x], 2 * x + 2);
				CHECK_INT(cb[0], 107);
				CHECK_INT(cr[0], 192);
				continue;
			}
			CHECK_INT(y0[x], (2 * x + 4 * p) & 255);
			CHECK_INT(y1[x], (2 * x + 4 * p + 2) & 255);
			CHECK_INT(cb[x / 2], 128);
			CHECK_INT(cr[x / 2], 128);
		}
	}
	*(bool *)ctx = true;
	return 0;
}

static int take_small(void *ctx, unsigned width, unsigned height, camera_pair_fn pair, void *pair_ctx) {
	uint8_t y0[128], y1[128], cb[64], cr[64];
	CHECK_INT(width, 128);
	CHECK_INT(height, 96);
	if (width != 128)
		return -EINVAL;
	pair(pair_ctx, 0, y0, y1, cb, cr);
	CHECK_INT(y0[2], 10);
	CHECK_INT(y1[2], 15);
	CHECK_INT(cb[1], 128);
	*(bool *)ctx = true;
	return 0;
}

static unsigned pairs;
static int take_picture(void *ctx, unsigned width, unsigned height, camera_pair_fn pair, void *pair_ctx) {
	uint8_t y0[176], y1[176], cb[88], cr[88];
	(void)ctx;
	for (unsigned p = 0; p < height / 2; p++, pairs++) {
		pair(pair_ctx, p, y0, y1, cb, cr);
		for (unsigned x = 0; x < width / 2; x++) {
			/* The scene's blue is dark, its red grows from the left and its green to the bottom. */
			CHECK(cb[x] <= 140);
			if (failures)
				return -EIO;
		}
	}
	return 0;
}

static void whole_day(const char *name, unsigned width, unsigned height) {
	unsigned steps = width < 640 ? 3 : 5, w, h;
	struct got got = {0};
	struct camera_screen screen = {NULL, 132, 105};

	CHECK(phone_is(name));
	CHECK_INT(camera_view((uint16_t[4]){0}, 2, 2), -EINVAL);
	CHECK_INT(camera_open(), 0);
	CHECK_INT(cpu_level, CPU_LEVEL_104M);
	CHECK(port.dma && !port.slow && dma_words);
	CHECK_INT(camera_still_size(0, &w, &h), 0);
	CHECK(w == width && h == height);
	CHECK_INT(camera_still_size(width < 640 ? 3 : 4, &w, &h), -EINVAL);
	for (unsigned zoom = 0; zoom < steps; zoom++)
		check_view(zoom);
	CHECK_INT(sensor[0x20], 0x10);
	CHECK_INT(camera_aim(0, steps), -EINVAL);
	CHECK_INT(camera_zoom(0), 10);
	CHECK_INT(camera_zoom(steps - 1), 10 * (int)steps);
	CHECK_INT(camera_exposure(3), 0);
	CHECK_INT(sensor[0x31], 6);
	CHECK_INT(camera_exposure(-3), 0);
	CHECK_INT(sensor[0x31], 0);
	CHECK_INT(camera_exposure(4), -EINVAL);

	/* The still: the whole sensor, its mode on the S1D13732 only, and the view's mode again. */
	CHECK_INT(camera_jpeg_file(0, 0, 90, take_file, &got), 0);
	CHECK(got.same && stills == 1);
	CHECK_INT(reg[0x1012] << 8 | reg[0x1014], width);
	CHECK_INT(reg[0x100e] << 8 | reg[0x1010], height);
	if (big()) {
		CHECK_INT(still_edge, HAL_EXTI_RISING);
		CHECK_INT(line_edge, HAL_EXTI_FALLING);
		CHECK_INT(reg[0xf04], 0xc4);
	}
	CHECK_INT(sensor[0x20], 0x10);
	/* The wallpaper: a portrait cut. */
	CHECK_INT(camera_jpeg_file(width < 640 ? 2 : 3, 0, 80, take_file, &got), 0);
	CHECK_INT(reg[0x1012] << 8 | reg[0x1014], width < 640 ? 216 : 180);
	CHECK_INT(reg[0x100e] << 8 | reg[0x1010], width < 640 ? 288 : 240);
	CHECK_INT(camera_picture(0, 0, CAMERA_FLASH_OFF, take_picture, NULL), -ENOTSUP);
	check_view(1);

	pairs = 0;
	CHECK_INT(camera_aim_video(176, 144, 0), 0);
	CHECK_INT(camera_video_frame(176, 144, take_picture, NULL, &screen), 0);
	CHECK_INT(pairs, 72);
	CHECK_INT(sensor[0x20], 0x17);
	CHECK_INT(camera_video_frame(320, 240, take_picture, NULL, NULL), -EINVAL);
	struct camera_video_stats stats_now;
	CHECK_INT(camera_video_frame(176, 144, take_picture, NULL, NULL), 0);
	camera_video_stats(&stats_now);
	CHECK(stats_now.sensor_us > 60000 && stats_now.sensor_us < 70000);
	check_view(0);
	CHECK_INT(sensor[0x20], 0x10);
	CHECK_INT(warnings, 0);
	closed_cleanly();
}

static void troubles(const char *name) {
	static uint16_t rgb[132 * 99];
	struct got got = {0};

	/* No sensor: everything off again, and it can be tried once more. */
	CHECK(phone_is(name));
	missing = true;
	CHECK_INT(camera_open(), -ENODEV);
	CHECK(!clock_on && !locked && pin39 == 0x1234 && !(reg[big() ? 0x30c : 0x64] & 1));
	missing = false;
	CHECK_INT(camera_open(), 0);
	/* Frames that stop: an error, not a hang; and the next one when they are back. */
	CHECK_INT(camera_view(rgb, 132, 99), 0);
	frozen = true;
	CHECK_INT(camera_view(rgb, 132, 99), -EIO);
	frozen = false;
	CHECK_INT(camera_view(rgb, 132, 99), 0);
	/* An abort lasts until the close. */
	camera_abort();
	CHECK_INT(camera_view(rgb, 132, 99), -ECANCELED);
	CHECK_INT(camera_jpeg_file(0, 0, 80, take_file, &got), -ECANCELED);
	closed_cleanly();

	/* A phone whose frame line doesn't move. */
	CHECK(phone_is(name));
	no_line = true;
	CHECK_INT(camera_open(), 0);
	check_view(0);
	CHECK(port.blind && warnings == 1);
	CHECK_INT(camera_jpeg_file(0, 0, 80, take_file, &got), 0);
	CHECK(got.same);
	closed_cleanly();

	/* DMA that never ends: that picture is lost, the CPU reads the next. */
	CHECK(phone_is(name));
	CHECK_INT(camera_open(), 0);
	dma_fails = true;
	CHECK_INT(camera_view(rgb, 132, 99), -EIO);
	check_view(0);
	closed_cleanly();

	/* Memory that doesn't answer the test is said in the log, and the camera still tried. */
	CHECK(phone_is(name));
	deaf_memory = true;
	CHECK_INT(camera_open(), 0);
	CHECK(warnings == 1 && !port.dma);
	closed_cleanly();
}

int main(void) {
	struct got got = {0};
	unsigned w, h;

	whole_day("s65", 1280, 960);
	whole_day("s66", 1280, 960);
	whole_day("cx75", 1280, 1024);
	whole_day("cx65", 640, 480);
	whole_day("c65", 352, 288);
	troubles("s65");
	troubles("cx65");

	/* S66 with its frame line, but an encoder that stalls: the photo comes from the raw view. */
	CHECK(phone_is("s66"));
	CHECK_INT(camera_open(), 0);
	check_view(0);
	CHECK(!port.blind);
	truncated = true;
	CHECK_INT(camera_jpeg_file(0, 0, 80, take_file, &got), -ENOTSUP);
	truncated = false;
	CHECK(port.blind);
	bool fallback = false;
	red_patch = true;
	CHECK_INT(camera_picture(0, 0, CAMERA_FLASH_OFF, take_raw, &fallback), 0);
	CHECK(fallback);
	red_patch = false;
	check_view(0);
	closed_cleanly();

	/* S66: no sensor edge. Keep the live single-frame path across the
	 * normal light checks, a lost frame and consecutive photographs. */
	CHECK(phone_is("s66"));
	no_line = true;
	CHECK_INT(camera_open(), 0);
	check_view(0);
	CHECK(reg[0x112] & 0x40);
	CHECK_INT(reg[0x240], 0x8100);
	CHECK_INT(reg[0x100], 1);
	memset(memory, 0, sizeof(memory));
	check_view(0);
	CHECK(!picture_due);
	for (unsigned i = 0; i < 48; i++) {
		sensor[0] = i & 1 ? 0xff : 0;
		check_view(0);
		CHECK_INT(hal_sgold_camera()->mode, SIECAMERA_MODE_PREVIEW);
	}
	skip_frame = true;
	check_view(0);
	CHECK(!skip_frame);
	red_patch = true;
	static uint16_t preview[132 * 99];
	CHECK_INT(camera_view(preview, 132, 99), 0);
	CHECK_INT(preview[0], 0xf800);
	CHECK_INT(preview[1], 0xf800);
	red_patch = false;
	frozen = true;
	CHECK_INT(camera_view((uint16_t[132 * 99]){0}, 132, 99), -EIO);
	frozen = false;
	check_view(0);
	CHECK_INT(stills, 0);
	reg[0xa02] = 0x80;
	got.n = 0;
	CHECK_INT(camera_jpeg_file(0, 0, 80, take_file, &got), -ENOTSUP);
	CHECK_INT(stills, 0);
	CHECK_INT(got.n, 0);
	CHECK_INT(reg[0xa02], 0x80);
	CHECK_INT(reg[0x100], 1);
	bool encoded = false;
	noisy_large = true;
	CHECK_INT(camera_picture(0, 0, CAMERA_FLASH_OFF, take_small, &encoded), 0);
	CHECK(encoded);
	noisy_large = encoded = false;
	check_view(0);
	lost_tail = true;
	CHECK_INT(camera_picture(0, 0, CAMERA_FLASH_OFF, take_raw, &encoded), -EIO);
	CHECK(!encoded);
	lost_tail = false;
	red_patch = true;
	CHECK_INT(camera_picture(0, 0, CAMERA_FLASH_OFF, take_raw, &encoded), 0);
	CHECK(encoded);
	red_patch = false;
	check_view(0);
	closed_cleanly();

	/* A missed encoder end event still permits a complete file. */
	CHECK(phone_is("s65"));
	CHECK_INT(camera_open(), 0);
	check_view(0);
	missed_end = true;
	CHECK_INT(camera_jpeg_file(0, 0, 80, take_file, &got), 0);
	CHECK(got.same && got.n == sizeof(file));
	closed_cleanly();

	/* A chip that reports 16 MB: no photo, and nothing past the buffer is read for the log. */
	CHECK(phone_is("cx65"));
	CHECK_INT(camera_open(), 0);
	endless = true;
	CHECK_INT(camera_jpeg_file(0, 0, 80, take_file, &got), -EIO);
	endless = false;
	CHECK_INT(camera_jpeg_file(0, 0, 80, take_file, &got), 0);
	closed_cleanly();

	/* Too large for the FIFO: coarser until it fits. */
	CHECK(phone_is("s65"));
	CHECK_INT(camera_open(), 0);
	too_large = true;
	CHECK_INT(camera_jpeg_file(0, 0, 90, take_file, &got), 0);
	CHECK(got.same && stills == 3 && reg[0xf04] == 0x8f);
	/* The card's use of the chip goes on after the camera's. */
	CHECK(hal_sgold_camera_begin());
	CHECK(hal_bridge_wake(HAL_BRIDGE_CARD));
	hal_sgold_camera_end();
	CHECK_INT(camera_close(), 0);
	CHECK(hal_bridge_awake() && clock_on == 1);
	CHECK(hal_sgold_camera_begin());
	hal_bridge_sleep(HAL_BRIDGE_CARD);
	hal_sgold_camera_end();
	CHECK(!hal_bridge_awake() && !clock_on);

	/* Phones of the image without a camera. */
	for (unsigned i = 0; i < 2; i++) {
		CHECK(phone_is(i ? "sk65" : "sp65"));
		CHECK_INT(camera_open(), -ENODEV);
		CHECK_INT(camera_still_size(0, &w, &h), -ENODEV);
	}
	return check_result("sgold_camera");
}
