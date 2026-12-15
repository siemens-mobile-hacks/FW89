/* SPDX-License-Identifier: MIT */
/* Exercise the display's blocking flushes using a DMA completion we can delay. */
#include <errno.h>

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
static uint32_t pixel;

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
	if (behavior == LATE)
		complete(-EIO);
	if (behavior != NORMAL)
		return false;
	if (!posts)
		complete(0);
	hal_sem_wait(s);
	return true;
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

#define PANEL {.width = 2, .height = 2, .init = hal_dif_init, .set_mode = mode, \
        .set_window = window, .write = panel_write_pixels}
const struct panel panel_jbt6k71 = PANEL;
const struct panel panel_ssd1286 = PANEL;
const struct panel panel_l2f50333t = PANEL;
const struct panel panel_pd161971a = {.name = "pd161971a", .width = 2, .height = 2,
        .init = hal_dif_init, .set_mode = mode, .set_window = window, .write = panel_write_pixels};

void *hal_dma_alloc(size_t size) {
	static uint32_t buf[16];
	CHECK(size <= sizeof(buf));
	return size <= sizeof(buf) ? buf : NULL;
}

int hal_dif_write_pixels(const uint16_t *px, size_t n) {
	(void)px;
	(void)n;
	return 0;
}

int hal_dif_init(void) { return 0; }
static int strap = 7;
int hal_dif_panel_strap(void) { return strap; }
int hal_dif_vd_loopback(void) { return 0; }
void hal_dif_panel_reset(bool active) { (void)active; }
int hal_light_display(unsigned int pwm) { (void)pwm; return 0; }
int hal_light_init(void) { return 0; }
int hal_light_boost_off(void) { return 0; }
int blit_init(void) { return 0; }
void hal_mutex_init(hal_mutex_t *m) { (void)m; }
void hal_mutex_lock(hal_mutex_t *m) { (void)m; }
void hal_mutex_unlock(hal_mutex_t *m) { (void)m; }
void hal_log(enum hal_log_level l, const char *fmt, ...) { (void)l; (void)fmt; }
void hal_msleep(uint32_t ms) { (void)ms; }
uint64_t hal_time_us(void) { return 0; }
uint32_t gfx_now(void) { return 0; }
void gfx_stat_add(enum gfx_stage stage, uint32_t us, uint32_t n) {
	(void)stage;
	(void)us;
	(void)n;
}

static int flush(int fmt) {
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
	display_get_info(&info);
	CHECK_STR(info.detected, "pd161971a");
	CHECK_STR(info.panel, "pd161971a");
	CHECK_INT(info.panel_strap, 0x28);
	return check_result("display pd161971a");
}

int main(int argc, char **argv) {
	struct display_info info;

	(void)argv;
	if (argc > 1)
		return pd161971a();

	/* EL71: CS1 follows CD (an L5F30007T); S75: a = 0, b = 1 (the LR38826A). No driver. */
	strap = 0x02;
	CHECK_INT(display_init(), -ENODEV);
	strap = 7;
	CHECK_INT(display_init(), 0);
	display_get_info(&info);
	CHECK_INT(info.panel_strap, 7);
	/* The emulator's reading: GPIO 108 low both times, no frame sync. Only the EL71 checks it. */
	CHECK_INT(info.vd_loopback, fw89_board_is(FW89_PHONE_EL71) ? 0 : -1);
	CHECK_STR(info.detected, fw89_board_is(FW89_PHONE_EL71) ? "jbt6k71" : "ssd1286");
	for (int fmt = 0; fmt < 3; fmt++) {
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
	CHECK_INT(info.recoveries, 3);
	CHECK(!display_recover());
	return check_result("display");
}
