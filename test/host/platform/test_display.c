/* SPDX-License-Identifier: MIT */
/* Exercise the display's blocking flushes using a DMA completion we can delay. */
#include <errno.h>
#include <string.h>

#include <board.h>

#include <hal/dif.h>
#include <hal/light.h>
#include <hal/os.h>
#include <platform/blit.h>
#include <platform/display.h>
#include <platform/gfxstats.h>

#include "../lib/check.h"
#include "panel.h"

static hal_dif_done_fn callback;
static void *callback_arg;
static unsigned posts;
static enum { STUCK, LATE, NORMAL } behavior;
static uint32_t pixel = 0x1234abcdu, copy;
static bool check_copy, fail_blit;
static unsigned blits;
static bool cd_high, fail_io;
static unsigned keys_light, light, prefill, cleared, events;
static uint16_t trace[256];

void hal_dif_pixel_cd_high(bool high) { cd_high = high; }

static int record(bool cd, const uint8_t *data, size_t n) {
	if (fail_io)
		return -EIO;
	if (n == 132 * 3) {
		CHECK(cd == cd_high);
		for (size_t i = 0; i < n; i++)
			CHECK_INT(data[i], cd_high ? 0 : 255);
		prefill++;
		return 0;
	}
	for (size_t i = 0; i < n; i++) {
		if (events >= 256)
			return -ENOSPC;
		trace[events++] = (cd ? 0x100 : 0) | data[i];
	}
	return 0;
}

int hal_dif_write_cmd(const uint8_t *data, size_t n) { return record(true, data, n); }
int hal_dif_write_data(const uint8_t *data, size_t n) { return record(false, data, n); }

static bool idle_busy;

static void complete(int status) {
	hal_dif_done_fn done = callback;
	callback = NULL;
	done(status, callback_arg);
}

bool hal_dif_busy(void) {
	return callback != NULL;
}

bool hal_dif_cancel(void) {
	if (!callback)
		return false;
	callback = NULL;
	return true;
}

int hal_dif_write_pixels_async(const uint16_t *px, size_t n, hal_dif_done_fn done, void *arg) {
	(void)px;
	(void)n;
	callback = done;
	callback_arg = arg;
	return 0;
}

int hal_dif_write_argb_async(const uint32_t *px, size_t n, hal_dif_done_fn done, void *arg) {
	return hal_dif_write_pixels_async((const uint16_t *)px, n, done, arg);
}

int hal_dif_write_vuy_async(const uint32_t *px, size_t n, hal_dif_done_fn done, void *arg) {
	return hal_dif_write_argb_async(px, n, done, arg);
}

void hal_sem_init(hal_sem_t *s, unsigned int value) {
	(void)s;
	posts = value;
}

void hal_sem_post(hal_sem_t *s) {
	(void)s;
	posts++;
}

void hal_sem_wait(hal_sem_t *s) {
	(void)s;
	CHECK(posts > 0);
	if (posts)
		posts--;
}

bool hal_sem_timedwait(hal_sem_t *s, uint32_t ms) {
	(void)ms;
	if (check_copy)
		CHECK_INT(copy, pixel);
	if (behavior == LATE)
		complete(-EIO);
	if (behavior != NORMAL)
		return false;
	if (!posts)
		complete(0);
	hal_sem_wait(s);
	return true;
}

static unsigned offs;
static int locks;

static int off(void) {
	CHECK(!hal_dif_busy());
	CHECK(locks > 0);
	offs++;
	return 0;
}

static int mode(const struct panel_mode *p) {
	(void)p;
	return 0;
}

static int window(unsigned int x, unsigned int y, unsigned int end_x, unsigned int end_y) {
	(void)x;
	(void)y;
	(void)end_x;
	(void)end_y;
	return 0;
}

static unsigned idles, wakes;
static bool panel_idle, may_be_lit;

static int idle(bool in) {
	CHECK(!hal_dif_busy());                 /* never into a transfer */
	CHECK(!light || (!in && may_be_lit)); /* behind a dark screen */
	panel_idle = in;
	if (in)
		idles++;
	else
		wakes++;
	return 0;
}

#define PANEL {.width = 2, .height = 2, .init = hal_dif_init, .set_mode = mode, \
        .set_window = window, .write = panel_write_pixels, .idle = idle, .off = off}
const struct panel panel_jbt6k71 = PANEL;
const struct panel panel_ssd1286 = PANEL;
const struct panel panel_l2f50333t = PANEL;
const struct panel panel_pd161971a = {.name = "pd161971a", .width = 2, .height = 2,
        .init = hal_dif_init, .set_mode = mode, .set_window = window, .write = panel_write_pixels};

static uint32_t dma_buf[132 * 8];
static bool dma_in_use;

void *hal_dma_alloc(size_t size) {
	CHECK(!dma_in_use);
	CHECK(size <= sizeof(dma_buf));
	if (size > sizeof(dma_buf) || dma_in_use)
		return NULL;
	dma_in_use = true;
	return dma_buf;
}

void hal_dma_free(void *p) {
	CHECK(dma_in_use && p == dma_buf);
	dma_in_use = false;
}

int hal_dif_write_pixels(const uint16_t *px, size_t n) {
	(void)px;
	cleared += n;
	return 0;
}

int hal_dif_init(void) { return 0; }
static int strap = 7;
int hal_dif_panel_strap(void) { return strap; }
int hal_dif_vd_loopback(void) { return 0; }
void hal_dif_panel_reset(bool active) { (void)active; }
static int light_error;
int hal_light_levels(unsigned int display, unsigned int keypad) {
	if (!light_error) {
		light = display;
		keys_light = keypad;
	}
	return light_error;
}
int hal_light_keypad(bool follow) { (void)follow; return 0; }
int hal_light_init(void) { return 0; }
int hal_light_boost_off(void) { return 0; }
int blit_init(void) { return 0; }
int blit_copy16(uint16_t *dst, int dst_stride, const uint16_t *src, int src_stride, int w, int h) {
	CHECK(check_copy && hal_dif_busy());
	CHECK_INT(w, 2);
	CHECK_INT(h, 1);
	CHECK_INT(dst_stride, w);
	CHECK_INT(src_stride, w);
	blits++;
	if (fail_blit)
		return -ENODEV;
	memcpy(dst, src, sizeof(pixel));
	return 0;
}
void hal_mutex_init(hal_mutex_t *m) { (void)m; }

/* Another thread sets the light as soon as no lock is held any more. */
static int other_level = -1;

void hal_mutex_lock(hal_mutex_t *m) {
	(void)m;
	locks++;
}

bool hal_mutex_timedlock(hal_mutex_t *m, uint32_t timeout_ms) {
	(void)timeout_ms;
	hal_mutex_lock(m);
	return true;
}

void hal_mutex_unlock(hal_mutex_t *m) {
	(void)m;
	if (--locks == 0 && other_level >= 0) {
		unsigned int level = (unsigned int)other_level;

		other_level = -1;
		CHECK_INT(display_backlight_set(level), 0);
	}
}
void hal_log(enum hal_log_level l, const char *fmt, ...) { (void)l; (void)fmt; }
void hal_msleep(uint32_t ms) {
	(void)ms;
	if (idle_busy && callback) {
		idle_busy = false;
		complete(0);
	}
}
uint64_t hal_time_us(void) { return 0; }
uint32_t gfx_now(void) { return 0; }
void gfx_stat_add(enum gfx_stage stage, uint32_t us, uint32_t n) {
	(void)stage;
	(void)us;
	(void)n;
}

static void ignore_done(int status, void *arg) {
	(void)status;
	(void)arg;
}

static int flush(int fmt) {
	if (fmt >= 3) {
		fail_blit = fmt == 4;
		unsigned before = blits;
		copy = 0;
		check_copy = true;
		int ret = display_flush_copy(0, 0, 1, 0, (const uint16_t *)&pixel, (uint16_t *)&copy);
		check_copy = false;
		CHECK_INT(blits, before + 1);
		if (!ret)
			CHECK_INT(copy, pixel);
		return ret;
	}
	if (fmt == 0)
		return display_flush(0, 0, 1, 0, (const uint16_t *)&pixel);
	if (fmt == 1)
		return display_flush_argb(0, 0, 0, 0, &pixel);
	return display_flush_vuy(0, 0, 0, 0, &pixel);
}

/* EL71, E71: D0 and D1 follow, CD doesn't (the E71 prototype's 0x28): type 3 on every ID. */
static int pd161971a(void) {
	struct display_info info;

	strap = 0x28;
	CHECK_INT(display_init(), 0);
	CHECK(!dma_in_use);
	display_get_info(&info);
	CHECK_STR(info.detected, "pd161971a");
	CHECK_STR(info.panel, "pd161971a");
	CHECK_INT(info.panel_strap, 0x28);
	CHECK_INT(display_backlight_set(5), 0);
	CHECK_INT(display_backlight_set(0), 0);
	return check_result("display pd161971a");
}

static int s75_panel(const char *name) {
	struct display_info info;
	bool sharp = !strcmp(name, "lr38826a");
	strap = sharp ? 2 : 4;
	fail_io = true;
	CHECK_INT(display_init(), -EIO);
	CHECK_INT(display_backlight_set(5), -ENODEV);
	CHECK_INT(light, 0);
	fail_io = false;
	CHECK_INT(display_init(), 0);
	CHECK(!dma_in_use);
	display_get_info(&info);
	CHECK_STR(info.panel, name);
	CHECK_STR(info.detected, name);
	CHECK_INT(cd_high, sharp);
	CHECK_INT(prefill, 176);
	CHECK_INT(cleared, 132 * 176);
	static const uint16_t start_pcf[] = {0x12c, 0x126, 4, 0x111, 0x129, 0x13a, 5};
	static const uint16_t start_lr[] = {0xfd, 0xfd, 0xfd, 0xfd, 0xef, 0, 1, 0x10, 1, 0};
	CHECK_INT(memcmp(trace, sharp ? start_lr : start_pcf,
	                  sharp ? sizeof(start_lr) : sizeof(start_pcf)), 0);
	CHECK_INT(display_backlight_set(5), 0);
	CHECK_INT(light, 64);
	CHECK(!display_backlight_scale(100, 100));
	CHECK(display_backlight_scale(50, 1));
	CHECK_INT(display_backlight_set(5), 0);
	CHECK(light == 32 && keys_light == 1); /* a lit light stays lit */
	CHECK(display_backlight_scale(100, 100));
	CHECK_INT(display_backlight_set(5), 0);
	events = 0;
	CHECK_INT(display_sleep(true), 0);
	CHECK_INT(trace[0], sharp ? 0xef : 0x128);
	CHECK_INT(trace[events - 1], sharp ? 0 : 0x110);
	events = 0;
	CHECK_INT(display_sleep(false), 0);
	CHECK_INT(trace[0], sharp ? 0xef : 0x111);
	static const uint16_t pcf[] = {0x13a, 5, 0x12a, 3, 4, 0x12b, 7, 7, 0x12c};
	static const uint16_t lr[] = {0xef, 0, 0x10, 0x0c, 0x7e, 0x8d, 0xef, 0, 0x12, 3,
	                              0x15, 4, 0x13, 7, 0x16, 7, 0x14, 3, 0x17, 7};
	events = 0;
	behavior = NORMAL;
	CHECK_INT(display_flush(3, 7, 4, 7, (const uint16_t *)&pixel), 0);
	CHECK_INT(events * sizeof(trace[0]), sharp ? sizeof(lr) : sizeof(pcf));
	CHECK_INT(memcmp(trace, sharp ? lr : pcf, sharp ? sizeof(lr) : sizeof(pcf)), 0);
	return check_result(name);
}

int main(int argc, char **argv) {
	struct display_info info;

	if (argc > 1)
		return fw89_board_is(FW89_PHONE_S75) ? s75_panel(argv[1]) : pd161971a();

	if (fw89_board_is(FW89_PHONE_EL71)) {
		strap = 0x02;
		CHECK_INT(display_init(), -ENODEV);
	}
	strap = 7;
	CHECK_INT(display_init(), 0);
	CHECK(!dma_in_use);
	display_get_info(&info);
	CHECK_INT(info.panel_strap, 7);
	/* The emulator's reading: GPIO 108 low both times, no frame sync. Only the EL71 checks it. */
	CHECK_INT(info.vd_loopback, fw89_board_is(FW89_PHONE_EL71) ? 0 : -1);
	CHECK_STR(info.detected, fw89_board_is(FW89_PHONE_EL71) ? "jbt6k71" : "ssd1286");
	for (int fmt = 0; fmt < 5; fmt++) {
		behavior = STUCK;
		CHECK_INT(flush(fmt), -ETIMEDOUT);
		CHECK(!hal_dif_busy());
		if (callback)
			complete(-EIO);
		behavior = NORMAL;
		CHECK_INT(flush(fmt), 0);
		CHECK(!hal_dif_busy());
		callback = NULL;
		behavior = LATE;
		CHECK_INT(flush(fmt), -EIO);
		CHECK_INT(posts, 0);
		behavior = NORMAL;
		CHECK_INT(flush(fmt), 0);
		CHECK(!hal_dif_busy());
		callback = NULL;
	}
	display_get_info(&info);
	CHECK_INT(info.recoveries, 5);
	CHECK(!display_recover());

	/* The panel's reduced mode, only while the screen is dark (doc/hw/display.md fact 72). */
	CHECK_INT(display_backlight_set(5), 0);
	CHECK_INT(idles + wakes, 0);
	/* A transfer that runs ends first. */
	CHECK_INT(display_flush_async(0, 0, 1, 0, (const uint16_t *)&pixel, ignore_done, NULL), 0);
	idle_busy = true;
	CHECK_INT(display_backlight_set(0), 0);
	CHECK_INT(idles, 1);
	/* Drawing in the dark doesn't wake it. */
	CHECK_INT(flush(0), 0);
	CHECK_INT(wakes, 0);
	CHECK_INT(display_backlight_set(0), 0);
	CHECK_INT(idles, 1);
	CHECK_INT(display_backlight_set(5), 0);
	CHECK_INT(wakes, 1);
	/* Two threads: the panel's mode is always the last light's. */
	other_level = 5;
	CHECK_INT(display_backlight_set(0), 0);
	CHECK(light && !panel_idle);
	other_level = 0;
	CHECK_INT(display_backlight_set(5), 0);
	CHECK(!light && panel_idle);
	wakes = 1;
	/* The bus stays busy: lit all the same, and the next flush wakes the panel first. */
	CHECK_INT(display_backlight_set(0), 0);
	CHECK_INT(display_flush_async(0, 0, 1, 0, (const uint16_t *)&pixel, ignore_done, NULL), 0);
	CHECK_INT(display_backlight_set(5), -EAGAIN);
	CHECK_INT(light, 64);
	CHECK_INT(display_backlight_get(), 5);
	CHECK_INT(wakes, 1);
	complete(0);
	may_be_lit = true;
	CHECK_INT(flush(0), 0);
	CHECK_INT(wakes, 2);
	/* Nothing is drawn: the caller's next try wakes it. */
	may_be_lit = false;
	CHECK_INT(display_backlight_set(0), 0);
	CHECK_INT(display_flush_async(0, 0, 1, 0, (const uint16_t *)&pixel, ignore_done, NULL), 0);
	CHECK_INT(display_backlight_set(5), -EAGAIN);
	complete(0);
	CHECK(panel_idle);
	may_be_lit = true;
	CHECK_INT(display_backlight_set(5), 0);
	CHECK(!panel_idle);
	wakes = 2;
	/* A light that fails leaves the panel as the light is. */
	may_be_lit = false;
	CHECK_INT(display_backlight_set(0), 0);
	light_error = -EIO;
	CHECK_INT(display_backlight_set(5), -EIO);
	CHECK(panel_idle);
	light_error = 0;
	CHECK_INT(display_backlight_set(5), 0);
	CHECK(!panel_idle);
	wakes = 2;
	CHECK_INT(display_backlight_dim(8), 0);
	CHECK_INT(wakes, 2);
	/* Switching off: after the transfer that runs, and nothing is drawn afterwards. */
	CHECK_INT(display_flush_async(0, 0, 1, 0, (const uint16_t *)&pixel, ignore_done, NULL), 0);
	idle_busy = true;
	CHECK_INT(display_off(), 0);
	CHECK_INT(offs, 1);
	CHECK_INT(locks, 0);
	CHECK_INT(display_flush(0, 0, 1, 0, (const uint16_t *)&pixel), -ENODEV);
	CHECK(!hal_dif_busy());
	return check_result("display");
}

bool hal_light_torch_on(void) {
	return false;
}
int hal_light_torch(bool enable) {
	(void)enable;
	return 0;
}
