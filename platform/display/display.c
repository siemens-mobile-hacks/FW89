/* SPDX-License-Identifier: MIT */
/* The display API (platform/display.h) on the board's panel driver, hal/dif and hal/light. */
#include <errno.h>
#include <string.h>

#include <board.h>
#include <hal/dif.h>
#include <hal/light.h>
#include <hal/os.h>
#include <platform/blit.h>
#include <platform/display.h>
#include <platform/gfxstats.h>

#ifdef FW89_UPDATER
#include "adopt.h"
#endif
#include "backlight_pwm.h"
#include "panel.h"

#define CLEAR_LINES      16
#define FLUSH_TIMEOUT_MS 1000u
#define IDLE_WAIT_MS     100u /* for a transfer to end; the longest takes a third of it */

static const struct panel *const panels[] = {
        [FW89_PANEL_JBT6K71] = &panel_jbt6k71,
        [FW89_PANEL_SSD1286] = &panel_ssd1286,
        [FW89_PANEL_L2F50333T] = &panel_l2f50333t,
};
/* The strap may replace the board's panel (EL71, E71: the PD161971A). */
#define PANEL (st.panel ? st.panel : panels[fw89_board()->panel])


static struct {
	const struct panel *panel;
	bool ready;
	bool id_read;
	uint32_t id;
	const char *detected;
	unsigned int backlight;
	unsigned int light_cut, key_cut; /* percent off (display_backlight_scale) */
	hal_mutex_t light_lock;
	/* Held while commands go to the panel: a flush starts, or its power mode changes. Taken after
	 * light_lock, never before. */
	hal_mutex_t panel_lock;
	bool idle, idle_wanted;
	bool restarting;
	bool shown;
	uint64_t start_us;
	uint32_t last_us;
	uint32_t stat_t0, stat_px;
	display_done_fn done;
	void *arg;
	hal_sem_t sem;
	int status;
	int strap;
	int vd_loopback;
	unsigned int recoveries;
	bool off;
} st = {.strap = -1, .vd_loopback = -1};

void panel_reset(unsigned int settle_ms) {
	hal_dif_panel_reset(true);
	hal_msleep(10);
	hal_dif_panel_reset(false);
	hal_msleep(settle_ms);
}

int panel_write_pixels(const uint16_t *px, size_t n, hal_dif_done_fn done, void *arg) {
	return hal_dif_write_pixels_async(px, n, done, arg);
}

static int clear(void) {
	size_t n = (size_t)PANEL->width * CLEAR_LINES;
	uint16_t *buf = hal_dma_alloc(n * sizeof(*buf));
	int ret;

	if (!buf)
		return -ENOMEM;
	memset(buf, 0, n * sizeof(*buf));
	ret = PANEL->set_window(0, 0, PANEL->width - 1u, PANEL->height - 1u);
	for (unsigned int y = 0; y < PANEL->height && ret == 0; y += CLEAR_LINES) {
		unsigned int lines = PANEL->height - y < CLEAR_LINES ? PANEL->height - y : CLEAR_LINES;

		ret = hal_dif_write_pixels(buf, (size_t)PANEL->width * lines);
	}
	hal_dma_free(buf);
	return ret;
}

/* The stock's VSYNC loopback check, logged only: FW89 doesn't sync frames (fact 73). */
static void check_vsync(void) {
	int vd = hal_dif_vd_loopback();

	if (vd < 0) {
		hal_log(HAL_LOG_WARN, "display: VD loopback not read (%d)", vd);
		return;
	}
	st.vd_loopback = vd;
	hal_log(HAL_LOG_INFO, "display: VD loopback (VD 100 -> GPIO 108) high %u low %u: %s",
	        (unsigned int)vd & 1u, (unsigned int)vd >> 1 & 1u,
	        vd == DISPLAY_VSYNC_PRESENT ? "frame sync present, as the stock would use it"
	                                    : "no frame sync, as in the stock");
}

/* EL71, E71: the stock's table (doc/hw/display.md facts 68, 69); types 2 and 3 have drivers. */
static int detect_el71(void) {
	int strap = hal_dif_panel_strap();

	if (strap < 0)
		return strap;
	st.strap = strap;
	unsigned int b = (unsigned int)strap;
	struct el71_panel p = el71_panel_from_strap(b, fw89_board_is(FW89_PHONE_EL71));
	bool driver = p.type == EL71_PANEL_JBT6K71 || p.type == EL71_PANEL_PD161971A;

	st.detected = el71_panel_name(p.type);
	hal_log(driver ? HAL_LOG_INFO : HAL_LOG_ERR,
	        "display: panel strap 0x%02x (cd %u%u d0 %u%u d1 %u%u): type %u %s, sub %u%s", b,
	        b & 1u, b >> 1 & 1u, b >> 2 & 1u, b >> 3 & 1u, b >> 4 & 1u, b >> 5 & 1u,
	        (unsigned int)p.type, st.detected, p.sub,
	        driver ? "" : ", which FW89 has no driver for");
	if (!driver)
		return -ENODEV;
	st.panel = p.type == EL71_PANEL_PD161971A ? &panel_pd161971a : NULL;
	check_vsync();
	return 0;
}

/*
 * S75: the stock firmware's panel detection (doc/hw/display.md facts 39-41). An unknown strap
 * gets the SSD1286, as in stock.
 */
static int detect(void) {
	if (fw89_board_is(FW89_PHONE_EL71) || fw89_board_is(FW89_PHONE_E71))
		return detect_el71();
	if (!fw89_board_is(FW89_PHONE_S75))
		return 0;
	int strap = hal_dif_panel_strap();

	if (strap < 0)
		return strap;
	st.strap = strap;
	enum panel_kind kind = panel_from_strap((unsigned int)strap);
	unsigned int b = (unsigned int)strap;

	st.detected = panel_kind_name(kind);
	st.panel = NULL;
	hal_dif_pixel_cd_high(kind == PANEL_KIND_LR38826A);
	switch (kind) {
		case PANEL_KIND_SSD1286:
			break;
		case PANEL_KIND_PCF8882:
			st.panel = &panel_pcf8882;
			break;
		case PANEL_KIND_LR38826A:
			st.panel = &panel_lr38826a;
			break;
		case PANEL_KIND_UNKNOWN:
			hal_log(HAL_LOG_WARN, "display: panel strap %u%u%u: unknown, ssd1286 as in stock",
			        b & 1u, b >> 1 & 1u, b >> 2 & 1u);
			return 0;
	}
	hal_log(HAL_LOG_INFO, "display: panel strap %u%u%u: %s", b & 1u, b >> 1 & 1u,
	        b >> 2 & 1u, st.detected);
	return 0;
}

int display_init(void) {
	static const struct panel_mode upright = {0};
	int ret;

	if (st.ready)
		return 0;
	hal_sem_init(&st.sem, 0);
	hal_mutex_init(&st.light_lock);
	hal_mutex_init(&st.panel_lock);
	if ((ret = hal_dif_init()) < 0 || (ret = hal_light_init()) < 0 || (ret = detect()) < 0)
		return ret;
	if ((ret = PANEL->init()) < 0 || (ret = PANEL->set_mode(&upright)) < 0)
		return ret;
	if (PANEL->probe) {
		if ((ret = PANEL->probe(&st.id)) < 0)
			return ret;
		st.id_read = true;
		if (st.id != PANEL->id)
			hal_log(HAL_LOG_WARN, "display: %s id 0x%04lx, expected 0x%04lx", PANEL->name,
			        (unsigned long)st.id, (unsigned long)PANEL->id);
	}
	if ((ret = clear()) < 0)
		return ret;
	if (blit_init() < 0)
		hal_log(HAL_LOG_WARN, "display: no DMA channel for blits");
	st.ready = true;
	hal_log(HAL_LOG_INFO, "display: %s %ux%u", PANEL->name, PANEL->width, PANEL->height);
	return 0;
}

#ifdef FW89_UPDATER
int display_adopt(int strap) {
	static const struct panel_mode upright = {0};
	int ret = hal_dif_adopt();

	if (ret < 0)
		return ret;
	hal_sem_init(&st.sem, 0);
	hal_mutex_init(&st.light_lock);
	hal_mutex_init(&st.panel_lock);
	if (fw89_board_is(FW89_PHONE_EL71) || fw89_board_is(FW89_PHONE_E71)) {
		if (el71_panel_from_strap((unsigned int)strap, fw89_board_is(FW89_PHONE_EL71)).type ==
		        EL71_PANEL_PD161971A)
			st.panel = &panel_pd161971a;
	} else if (fw89_board_is(FW89_PHONE_S75)) {
		enum panel_kind kind = panel_from_strap((unsigned int)strap);

		if (kind == PANEL_KIND_PCF8882)
			st.panel = &panel_pcf8882;
		else if (kind == PANEL_KIND_LR38826A)
			st.panel = &panel_lr38826a;
		hal_dif_pixel_cd_high(kind == PANEL_KIND_LR38826A);
	}
	if ((ret = PANEL->set_mode(&upright)) < 0)
		return ret;
	st.ready = true;
	return 0;
}
#endif

void display_get_info(struct display_info *info) {
	info->width = PANEL->width;
	info->height = PANEL->height;
	info->panel = PANEL->name;
	info->detected = st.detected;
	info->panel_id_read = st.id_read;
	info->panel_id = st.id;
	info->panel_id_matches = st.id_read && st.id == PANEL->id;
	info->panel_strap = st.strap;
	info->vd_loopback = st.vd_loopback;
	info->recoveries = st.recoveries;
}

static void flush_done(int status, void *arg) {
	(void)arg;
	st.last_us = (uint32_t)(hal_time_us() - st.start_us);
	gfx_stat_add(GFX_DIF, gfx_now() - st.stat_t0, st.stat_px);
	st.done(status, st.arg);
}

/* With panel_lock and an idle bus. */
static void idle_apply(void) {
	if (st.idle == st.idle_wanted || !PANEL->idle)
		return;
	int ret = PANEL->idle(st.idle_wanted);

	/* A half done mode is left as the reduced one, so that lighting up sets every register. */
	st.idle = ret < 0 || st.idle_wanted;
	if (ret < 0)
		hal_log(HAL_LOG_WARN, "display: panel %s: %d", st.idle_wanted ? "idle" : "wake", ret);
}

static bool wait_transfer(void) {
	for (unsigned int ms = 0; ms < IDLE_WAIT_MS && hal_dif_busy(); ms++)
		hal_msleep(1);
	return !hal_dif_busy();
}

static volatile bool drawing;

void display_set_drawing(bool on) {
	drawing = on;
}

bool display_drawing(void) {
	return drawing;
}

int display_bus_acquire(void) {
	hal_mutex_lock(&st.panel_lock);
	if (!st.off && wait_transfer())
		return 0;
	hal_mutex_unlock(&st.panel_lock);
	return -EBUSY;
}

void display_bus_release(void) {
	hal_mutex_unlock(&st.panel_lock);
}

/*
 * Lit or dark. The commands wait for a transfer that runs, and a flush waits for them, so nothing
 * drawn meanwhile is lost. If the bus stays busy, the next flush changes the mode. False: the mode
 * isn't changed yet.
 */
static bool set_idle(bool idle) {
	if (!PANEL->idle || st.off)
		return true;
	hal_mutex_lock(&st.panel_lock);
	st.idle_wanted = idle;
	if (st.idle != idle) {
		if (wait_transfer())
			idle_apply();
	}
	bool done = st.idle == idle;
	hal_mutex_unlock(&st.panel_lock);
	return done;
}

enum fmt { FMT_RGB565, FMT_ARGB, FMT_VUY };

static int flush_locked(int x1, int y1, int x2, int y2, const void *px, enum fmt fmt,
        display_done_fn done, void *arg) {
	if (x1 < 0 || y1 < 0 || x2 >= PANEL->width || y2 >= PANEL->height || x1 > x2 || y1 > y2 ||
	        done == NULL)
		return -EINVAL;
	if (hal_dif_busy())
		return -EBUSY;

	idle_apply();
	size_t n = (size_t)(x2 - x1 + 1) * (size_t)(y2 - y1 + 1);
	st.stat_t0 = gfx_now();
	st.stat_px = (uint32_t)n;
	int ret = PANEL->set_window(
	        (unsigned int)x1, (unsigned int)y1, (unsigned int)x2, (unsigned int)y2);
	if (ret < 0)
		return ret;
	st.done = done;
	st.arg = arg;
	st.start_us = hal_time_us();
	if (!st.shown) {
		st.shown = true;
		hal_log(HAL_LOG_INFO, "display: first frame at %lu ms",
		        (unsigned long)(hal_time_us() / 1000u));
	}
	/* Every panel's write is the plain DIF pixel transfer (panel_write_pixels). */
	if (fmt == FMT_ARGB)
		return hal_dif_write_argb_async(px, n, flush_done, NULL);
	if (fmt == FMT_VUY)
		return hal_dif_write_vuy_async(px, n, flush_done, NULL);
	return PANEL->write(px, n, flush_done, NULL);
}

static int flush_start(int x1, int y1, int x2, int y2, const void *px, enum fmt fmt,
        display_done_fn done, void *arg) {
	if (!st.ready)
		return -ENODEV;
	hal_mutex_lock(&st.panel_lock);
	int ret = st.off ? -ENODEV : flush_locked(x1, y1, x2, y2, px, fmt, done, arg);
	hal_mutex_unlock(&st.panel_lock);
	return ret;
}

int display_flush_async(
        int x1, int y1, int x2, int y2, const uint16_t *px, display_done_fn done, void *arg) {
	return flush_start(x1, y1, x2, y2, px, FMT_RGB565, done, arg);
}

int display_flush_argb_async(
        int x1, int y1, int x2, int y2, const uint32_t *px, display_done_fn done, void *arg) {
	return flush_start(x1, y1, x2, y2, px, FMT_ARGB, done, arg);
}

int display_flush_vuy_async(
        int x1, int y1, int x2, int y2, const uint32_t *px, display_done_fn done, void *arg) {
	return flush_start(x1, y1, x2, y2, px, FMT_VUY, done, arg);
}

static void blocking_done(int status, void *arg) {
	(void)arg;
	st.status = status;
	hal_sem_post(&st.sem);
}

static int flush_blocking(int x1, int y1, int x2, int y2, const void *px, enum fmt fmt,
        uint16_t *copy) {
	int ret = flush_start(x1, y1, x2, y2, px, fmt, blocking_done, NULL);

	if (ret < 0)
		return ret;
	if (copy) {
		/* The LCD and the screenshot cache read the same lent frame.
		   PL080 channel 2 yields to the display and card channels. */
		int w = x2 - x1 + 1, h = y2 - y1 + 1;
		if (blit_copy16(copy, w, px, w, w, h) < 0)
			memcpy(copy, px, (size_t)w * h * sizeof(*copy));
	}
	if (!hal_sem_timedwait(&st.sem, FLUSH_TIMEOUT_MS)) {
		if (display_recover())
			return -ETIMEDOUT;
		/* A late completion belongs to this frame, never the next one. */
		hal_sem_wait(&st.sem);
	}
	return st.status;
}

int display_flush(int x1, int y1, int x2, int y2, const uint16_t *px) {
	return flush_blocking(x1, y1, x2, y2, px, FMT_RGB565, NULL);
}

int display_flush_copy(int x1, int y1, int x2, int y2, const uint16_t *px, uint16_t *copy) {
	return flush_blocking(x1, y1, x2, y2, px, FMT_RGB565, copy);
}

int display_flush_argb(int x1, int y1, int x2, int y2, const uint32_t *px) {
	return flush_blocking(x1, y1, x2, y2, px, FMT_ARGB, NULL);
}

int display_flush_vuy(int x1, int y1, int x2, int y2, const uint32_t *px) {
	return flush_blocking(x1, y1, x2, y2, px, FMT_VUY, NULL);
}

uint32_t display_last_flush_us(void) {
	return st.last_us;
}

bool display_recover(void) {
	if (!st.ready || !hal_dif_cancel())
		return false;
	st.recoveries++;
	hal_log(HAL_LOG_ERR, "display: DMA timeout, transfer stopped and DIF set up again (%u)",
	        st.recoveries);
	return true;
}

int display_sleep(bool sleep) {
	if (!st.ready || st.off)
		return -ENODEV;
	hal_mutex_lock(&st.panel_lock);
	int ret = PANEL->sleep(sleep);
	st.idle = false; /* the wake-up sets every register */
	hal_mutex_unlock(&st.panel_lock);
	return ret;
}

int display_off(void) {
	if (!st.ready || st.off)
		return -ENODEV;
	/* The power goes next, whatever holds the lock or the bus. */
	bool locked = hal_mutex_timedlock(&st.panel_lock, IDLE_WAIT_MS);
	st.off = true;
	wait_transfer();
	int ret = PANEL->off ? PANEL->off() : PANEL->sleep(true);
	if (locked)
		hal_mutex_unlock(&st.panel_lock);
	return ret;
}

static unsigned int scaled(unsigned int pwm, unsigned int cut) {
	unsigned int out = pwm * (100 - cut) / 100;
	return pwm && !out ? 1 : out;
}

/* light_lock over all of it, so that the panel's mode is always the last light's. */
static int set_light(unsigned int level, unsigned int pwm) {
	if (!st.ready)
		return -ENODEV;
	hal_mutex_lock(&st.light_lock);
	int ret = -EBUSY;
	if (!st.restarting || !level) {
		if (level)
			set_idle(false);
		ret = hal_light_levels(scaled(pwm, st.light_cut), scaled(pwm, st.key_cut));
		if (ret == 0)
			st.backlight = level;
		/* Lit with the panel not awake: the caller tries again, as nothing may be drawn. */
		if (!set_idle(!st.backlight) && st.backlight && ret == 0)
			ret = -EAGAIN;
	}
	hal_mutex_unlock(&st.light_lock);
	return ret;
}

int display_backlight_set(unsigned int level) {
	return level > DISPLAY_BACKLIGHT_LEVELS ? -EINVAL : set_light(level, backlight_pwm[level]);
}

bool display_backlight_scale(unsigned int display, unsigned int keypad) {
	unsigned int light_cut = 100 - display, key_cut = 100 - keypad;
	bool changed = light_cut != st.light_cut || key_cut != st.key_cut;
	st.light_cut = light_cut;
	st.key_cut = key_cut;
	return changed;
}

int display_backlight_dim(unsigned int pwm) {
	return !pwm || pwm > backlight_pwm[1] ? -EINVAL : set_light(1, pwm);
}

int display_keypad_light(bool lit) {
	if (!st.ready)
		return -ENODEV;
	hal_mutex_lock(&st.light_lock);
	int ret = hal_light_keypad(lit);
	hal_mutex_unlock(&st.light_lock);
	return ret;
}

bool display_torch_available(void) {
	return fw89_board()->light_torch != FW89_LIGHT_TORCH_NONE;
}

bool display_torch_on(void) {
	return hal_light_torch_on();
}

/* Acquire light_lock before panel_lock just like set_light(). */
static int torch_locked(bool enable) {
	hal_mutex_lock(&st.panel_lock);
	int ret = !wait_transfer() ? -EBUSY : hal_light_torch(enable);
	hal_mutex_unlock(&st.panel_lock);
	return ret;
}

int display_torch_set(bool enable) {
	if (!st.ready || !display_torch_available())
		return -ENODEV;
	hal_mutex_lock(&st.light_lock);
	int ret = enable && (st.restarting || st.off) ? -EBUSY : torch_locked(enable);
	hal_mutex_unlock(&st.light_lock);
	return ret;
}

int display_backlight_prepare_reset(void) {
	if (!display_torch_available() && !fw89_board_is(FW89_PHONE_E71)) {
		display_backlight_set(0);
		return 0;
	}
	/* VBOOST also feeds the flash LED (doc/hw/board-el71.md facts 49, 52, 63).
	   Let the lit backlight drain it and verify LED2 off before resetting the pins.
	   A console restart can race powerd, including during the console drain. */
	if (!st.ready)
		return hal_light_boost_off();
	hal_mutex_lock(&st.light_lock);
	st.restarting = true;
	if (hal_light_torch_on())
		(void)torch_locked(false);
	int ret = hal_light_boost_off();
	if (ret == 0)
		st.backlight = 0;
	hal_mutex_unlock(&st.light_lock);
	return ret;
}

unsigned int display_backlight_get(void) {
	return st.backlight;
}
