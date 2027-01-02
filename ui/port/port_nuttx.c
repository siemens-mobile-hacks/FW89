/* SPDX-License-Identifier: MIT */
/*
 * LVGL on the phones (doc/architecture.md section 6, "UI" and "Display"): the UI thread, the
 * display driver (partial rendering into two SRAM buffers, sent by display_flush_async()), the
 * tick, /dev/keys, the bus endpoint and the console commands of application builds.
 */
#include <fw89/system/app.h>
#include <fw89/timer.h>
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <poll.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>

#include <bus/bus.h>
#ifdef FW89_DIAGNOSTICS
#include <fw89/system/store.h>
#include <fw89/system/update.h>
#endif
#include <platform/cpu.h>
#include <platform/display.h>
#include <platform/gfxstats.h>
#include <platform/input.h>
#include <platform/lagtrace.h>
#include <platform/logs.h>
#include <platform/paths.h>
#include <platform/power.h>
#include <platform/rtc.h>
#include <platform/watchdog.h>
#include <powerd/off_limit.h>
#include <powerd/powerd.h>

#include "lvgl.h"
#include "src/display/lv_display_private.h"
#ifdef FW89_CJK_PACKAGE
#include "ui/cjk_font.h"
#endif
#include "ui/core.h"
#include "ui/port.h"
#include "ui/ui.h"
#include "ui_assert.h"
#if defined(FW89_SGOLD_FULL) && !defined(FW89_RAMBOOT)
#include "ui_images.h"

/* SieFFS can take seconds to mount. Draw from ROM before LVGL and the saved
 * theme are available. The normal boot screen adds the glow and text. */
void ui_early_boot(void) {
	enum { SIZE = UI_IMG_BOOT_SIZE, N = SIZE * SIZE };
	struct display_info panel;
	display_get_info(&panel);
	if (panel.width < SIZE || panel.height < SIZE)
		return;
	uint16_t *pixels = malloc(3 * N);
	if (!pixels)
		return;
	if (fw89_inflate(pixels, 3 * N, ui_img_boot_snow, sizeof(ui_img_boot_snow)) == 3 * N) {
		const uint8_t *alpha = (const uint8_t *)(pixels + N);
		for (int i = 0; i < N; i++)
			if (alpha[i] < 128)
				pixels[i] = 0;
		int x = (panel.width - SIZE) / 2, y = (panel.height - SIZE) / 2;
		if (!display_flush(x, y, x + SIZE - 1, y + SIZE - 1, pixels))
			display_backlight_set(DISPLAY_BACKLIGHT_LEVELS);
	}
	free(pixels);
}
#endif
#ifdef FW89_ERASE_DRIVES
#include "sdk_port.h"
#include "sgold_format.h"
#include "start_piece.h"
#endif

#ifdef FW89_RAMBOOT
/* The wide screens' RAM image shares the internal SRAM with imgcheck's tables. */
#define BUF_ROWS (UI_DENSITY_COMPACT ? 44 : 36)
#else
#define BUF_ROWS (UI_DENSITY_COMPACT ? 44 : 40)
#endif
#define STACK_SIZE  16384
/* FW89's policy; the stock firmware waits forever (doc/hw/display.md fact 74). */
#define FLUSH_TIMEOUT_MS 100
#define CFG_DATA         FW89_VAR "/fw89-test.cfg"
#define CFG_CARD         "/card/fw89-test.cfg"
/* A UI thread stuck this long switches the phone off (platform/watchdog.h). */
#define WDT_TIMEOUT_MS 20000

#ifdef FW89_SGOLD_FULL
/* Whole frames in SDRAM: LVGL renders even a full invalidation before its first pixel goes out, and
 * the next one while DMA sends it. */
static uint16_t buf1[UI_MAX_W * UI_MAX_H] __attribute__((aligned(4)));
static uint16_t buf2[UI_MAX_W * UI_MAX_H] __attribute__((aligned(4)));
#else
/* Rendered here, sent by DMA (hal/dif cleans the D-cache first). */
static uint16_t buf1[UI_MAX_W * BUF_ROWS] __attribute__((section(".sram_noinit"), aligned(4)));
static uint16_t buf2[UI_MAX_W * BUF_ROWS] __attribute__((section(".sram_noinit"), aligned(4)));
#endif

static sem_t flush_sem;
static volatile bool flushing, flush_last, redraw_all;
static lv_display_t *flush_disp;
static int keys_fd = -1;
static struct bus *bus;
/* Written by other threads for the UI thread's attention (ui_port_wake()): a console command,
   the start's end, the CJK font's change. */
static int wake_fd[2] = {-1, -1};
static atomic_bool wake_pending;

void ui_port_wake(void) {
	if (wake_fd[1] >= 0 && !atomic_exchange(&wake_pending, true))
		(void)!write(wake_fd[1], "", 1);
}

static struct {
	pthread_mutex_t mx;
	pthread_cond_t cv;
	bool pending, started;
	int argc, ret;
	char **argv;
#ifdef FW89_DIAGNOSTICS
	char *reply;
	bool installing;
	struct ui_upload *upload;
#endif
} cmd = {.mx = PTHREAD_MUTEX_INITIALIZER, .cv = PTHREAD_COND_INITIALIZER};
static bool started_pending; /* ui_started() waits on cmd.cv until the UI thread took it */

size_t ui_heap_free(void) {
	return mallinfo().fordblks;
}

void ui_assert_failed(void) {
	printf("ui: FAIL LVGL assert\n");
	fflush(stdout);
	abort();
}

uint32_t ui_port_us(void) {
	return (uint32_t)cpu_time_us();
}

static volatile bool frozen;

void ui_port_freeze(void) {
	frozen = true;
}

void ui_port_alarm(int64_t utc) {
	bool on = utc > 0 && utc < UINT32_MAX;
	int ret = on ? rtc_alarm_arm((uint32_t)utc) : rtc_alarm_disarm();
	printf("ui: the RTC's alarm %lld: %d\n", (long long)utc, ret);
}

int64_t ui_port_alarm_started(void) {
	return rtc_alarm_started_at();
}

int ui_port_stock_zone(uint8_t *region, int8_t *quarters) {
	return rtc_stock_zone(region, quarters);
}

void ui_port_switch_off(void) {
#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
	lv_mem_monitor_t mon;
	lv_mem_monitor(&mon);
	printf("ui: LVGL high water %lu/%lu\n", (unsigned long)mon.max_used,
	        (unsigned long)mon.total_size);
#endif
	frozen = true;
#if !defined(FW89_SGOLD_FULL) || !defined(FW89_RAMBOOT)
	if (ui_power_off())
		return;
#endif
	off_limit_start(OFF_LIMIT_MS, power_off);
	printf("ui: sync\n");
	fflush(stdout);
	platform_log_flush();
	sync();
	off_limit_last();
	power_off();
}

void ui_port_restart(void) {
#if UI_HAS_RESTART
	frozen = true;
	if (ui_power_restart())
		return;
	off_limit_start(OFF_LIMIT_MS, power_restart);
	printf("ui: sync\n");
	fflush(stdout);
	platform_log_flush();
	sync();
	off_limit_last();
	power_restart();
#endif
}

void ui_port_lit(void) {
#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
	/* The cable image has no ADC or powerd. The keypad thread handles
	 * the idle timer and wake once the first frame reaches the display. */
	if (display_backlight_set(DISPLAY_BACKLIGHT_LEVELS) < 0)
		printf("ui: S66 backlight failed, continuing without light\n");
#else
	if (!ui_power_lit())
		display_backlight_set(DISPLAY_BACKLIGHT_DEFAULT);
#endif
}

static uint32_t tick_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)ts.tv_sec * 1000u + (uint32_t)(ts.tv_nsec / 1000000);
}

/* The panel's picture as the port last sent it, RGB565 (ui_port_frame()): what the switcher's
 * thumbnails are shrunk from, instead of rendering the screen left once more inside a key's
 * handling. Keep the SGOLD RAM boot's memory budget. A frame the DIF converted (YUV, ARGB) isn't copied:
 * the copy is stale until full-width areas have covered every row again. */
#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
#define FRAME_COPY 0
#else
#define FRAME_COPY 1
#endif
static struct {
	uint16_t *px;
	uint32_t frames;
	unsigned stale_rows;
	uint8_t stale[(UI_MAX_H + 7) / 8];
} fc;

static void frame_copy(int x1, int y1, int x2, int y2, const uint16_t *px) {
	if (!fc.px || x1 < 0 || y1 < 0 || x2 >= UI_SCREEN_W || y2 >= UI_SCREEN_H)
		return;
	size_t w = (size_t)(x2 - x1 + 1);
	for (int y = y1; y <= y2; y++, px += w) {
		memcpy(fc.px + (size_t)y * UI_SCREEN_W + x1, px, w * 2);
		if (fc.stale_rows && w == UI_SCREEN_W && (fc.stale[y / 8] & (1u << (y % 8)))) {
			fc.stale[y / 8] &= (uint8_t)~(1u << (y % 8));
			fc.stale_rows--;
		}
	}
}

static void frame_stale(void) {
	memset(fc.stale, 0, sizeof(fc.stale));
	for (int y = 0; y < UI_SCREEN_H; y++)
		fc.stale[y / 8] |= (uint8_t)(1u << (y % 8));
	fc.stale_rows = UI_SCREEN_H;
}

const uint16_t *ui_port_frame(uint32_t *frames) {
	lv_display_t *disp = lv_display_get_default();

	*frames = fc.frames;
	/* Changes not drawn yet (keys read in one batch before the refresh): the copy is behind. */
	if (disp && disp->inv_p)
		return NULL;
	return fc.px && !fc.stale_rows ? fc.px : NULL;
}

/* Apply only to the panel transfer, after saving the unmarked RGB pixels. */
static struct {
	unsigned mode, seconds;
	bool paused, owned;
} badge;

bool ui_port_record(bool active, unsigned indicator, bool paused, unsigned seconds) {
	if (active && !fc.px) {
		fc.px = malloc((size_t)UI_SCREEN_W * UI_SCREEN_H * 2);
		if (!fc.px)
			return false;
		badge.owned = true;
		frame_stale();
		lv_obj_invalidate(lv_screen_active());
	} else if (!active && badge.owned) {
		free(fc.px);
		fc.px = NULL;
		badge.owned = false;
	}
	unsigned mode = active && indicator < 2 ? indicator + 1 : 0;
	if (mode != badge.mode || paused != badge.paused || (mode == 2 && badge.seconds != seconds)) {
		badge.mode = mode;
		badge.seconds = seconds;
		badge.paused = paused;
		lv_area_t area = {UI_SCREEN_W / 2 - 16, 0, UI_SCREEN_W / 2 + 16, 10};
		lv_obj_invalidate_area(lv_screen_active(), &area);
	}
	return true;
}

/* The very top is the one place without text on nearly every screen. */
static void draw_line(const lv_area_t *a, uint16_t *px) {
	const int left = UI_SCREEN_W / 2 - 8;
	for (int y = a->y1; y <= a->y2 && y < 3; y++)
		for (int x = 0; x < 16; x++)
			if (left + x >= a->x1 && left + x <= a->x2 && !(badge.paused && x >= 6 && x < 10))
				px[(y - a->y1) * (a->x2 - a->x1 + 1) + left + x - a->x1] =
				        badge.paused ? 0xffe0 : 0xf800;
}

static void draw_badge(const lv_area_t *a, uint16_t *px) {
	if (badge.mode == 1) {
		draw_line(a, px);
		return;
	}
	static const unsigned digits[] = {
	        0x7b6f, 0x2492, 0x73e7, 0x73cf, 0x5bc9, 0x79cf, 0x79ef, 0x7249, 0x7bef, 0x7bcf};
	unsigned sec = badge.seconds;
	unsigned num[] = {sec / 600 % 10, sec / 60 % 10, sec / 10 % 6, sec % 10};
	int left = UI_SCREEN_W / 2 - 14;
	for (int y = 0; y < 9; y++) {
		if (y + 1 < a->y1 || y + 1 > a->y2)
			continue;
		for (int x = 0; x < 28; x++) {
			if (left + x < a->x1 || left + x > a->x2)
				continue;
			uint16_t color = 0;
			if (x < 9) {
				bool ink = badge.paused ? (x == 2 || x == 3 || x == 5 || x == 6) && y > 0 && y < 8
				                        : (x - 4) * (x - 4) + (y - 4) * (y - 4) <= 10;
				if (ink)
					color = badge.paused ? 0xffe0 : 0xf800;
			} else if (y >= 2 && y <= 6) {
				int z = x - 9;
				if (z == 8 || z == 9)
					color = z == 8 && (y == 3 || y == 5) ? 0xffff : 0;
				else {
					if (z > 9)
						z -= 2;
					if (z < 16 && z % 4 < 3 &&
					        (digits[num[z / 4]] & (1u << (14 - (y - 2) * 3 - z % 4))))
						color = 0xffff;
				}
			}
			px[(y + 1 - a->y1) * (a->x2 - a->x1 + 1) + left + x - a->x1] = color;
		}
	}
}
static void flush_done(int status, void *arg) {
	(void)status;
	flushing = false;
	if (flush_last && LAG_MARKED(LAG_DRAW))
		LAG_MARK(LAG_FLUSHED);
	lv_display_flush_ready(arg);
	sem_post(&flush_sem);
}

/* One refresh's counters for platform/gfxstats.h. */
static struct {
	uint32_t t0, wait, px;
	unsigned areas;
} refr;

/* From this long from a key's scan to its frame, the key's line goes into the log. */
#define KEY_LAG_US 300000u

/* One "ui-stats:" line per key press that changed the screen, from the key's arrival on the UI
 * thread to its frame's last area on the panel, timed by the STM: on the serial console, and in
 * the phone's log only when it lagged (KEY_LAG_US). flush is the time in the flush calls and waiting
 * for a transfer before the next area; render is the rest. */
static struct {
	uint32_t in, queued, handled, start, flush, px;
	unsigned areas;
	const char *key;
	bool pending, drawing;
} ks;

static void ks_key(const struct input_event *ev, uint32_t in) {
	/* Some shortcuts (including Settings and End) act only on release. */
	if (ev->type != INPUT_PRESS && ev->type != INPUT_REPEAT &&
	        !lv_display_get_default()->inv_p)
		return;
	if (!ks.pending) {
		ks.in = in;
		ks.queued = ev->time_us ? in - (uint32_t)ev->time_us : 0;
		ks.key = ev->role ? input_role_name(ev->role) : input_key_name(ev->key);
	}
	ks.handled = gfx_now();
	ks.pending = true;
}

static void ks_refresh(bool start) {
	if (start) {
		if (ks.pending && !ks.drawing) {
			ks.start = gfx_now();
			ks.flush = ks.px = ks.areas = 0;
			ks.drawing = true;
		}
		return;
	}
	if (!ks.drawing)
		return;
	ks.drawing = ks.pending = false;
	if (!ks.areas)
		return;
	uint32_t end = gfx_now(), draw = end - ks.start;
	uint32_t handle = ks.handled - ks.in, wait = ks.start - ks.handled;
	uint32_t render = draw > ks.flush ? draw - ks.flush : 0;
#if defined(FW89_SGOLD_FULL) && defined(FW89_RAMBOOT)
	unsigned long mhz = 0; /* a RAM image has no governor (platform/cpu.h): no clock to read */
#else
	struct cpu_clocks c;
	cpu_clocks(&c);
	unsigned long mhz = (unsigned long)((c.cpu_hz + 500000) / 1000000);
#endif
#define MS(us) (unsigned long)((us) / 1000), (unsigned long)((us) / 100 % 10)
	bool slow = ks.queued + handle + draw >= KEY_LAG_US;
	char path[96] = {0}, line[320];
	if (slow)
		ui_front_path(path, sizeof(path));
	int n = snprintf(line, sizeof(line), "ui-stats: key %s handle %lu.%lu wait %lu.%lu render %lu.%lu flush %lu.%lu "
	       "total %lu.%lu ms px %lu areas %u cpu %lu MHz queued %lu.%lu ms%s%s\n",
	        ks.key, MS(handle), MS(wait), MS(render), MS(ks.flush), MS(end - ks.in),
	        (unsigned long)ks.px, ks.areas, mhz, MS(ks.queued), slow ? " screen=" : "", path);
	/* Without the wait: a key that changed nothing has the next redraw's line, however late. */
	if (slow)
		fputs(line, stdout);
	else
		platform_log_console(line, (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1);
#undef MS
}

/* LVGL walks every display callback twice per layout request, even when
   filtered out. Keep a single entry for drawing and timing. */
static void display_event(lv_event_t *e) {
	lv_event_code_t code = lv_event_get_code(e);
	if (code == LV_EVENT_INVALIDATE_AREA) {
		display_set_drawing(true);
		return;
	}
	if (code == LV_EVENT_REFR_START) {
		ks_refresh(true);
		refr.t0 = GFX_NOW();
		refr.wait = refr.px = 0;
		refr.areas = 0;
		return;
	}
	if (code != LV_EVENT_REFR_READY)
		return;
	ks_refresh(false);
	display_set_drawing(false);
	if (!refr.areas)
		return;
	uint32_t total = GFX_NOW() - refr.t0;
	GFX_ADD_US(GFX_REFRESH, total, refr.px);
	GFX_ADD_US(GFX_RENDER, total - refr.wait, refr.px);
}

static void flush_cb(lv_display_t *disp, const lv_area_t *a, uint8_t *px) {
	refr.areas++;
	refr.px += (uint32_t)lv_area_get_size(a);
	flush_disp = disp;
	flushing = true;
	flush_last = lv_display_flush_is_last(disp);
	if (LAG_MARKED(LAG_UPDATE)) {
		LAG_MARK(LAG_DRAW);
		if (flush_last)
			LAG_COUNT_FRAME();
	}
	uint32_t t0 = gfx_now();
	if (badge.mode && a->y1 <= 9) {
		frame_copy(a->x1, a->y1, a->x2, a->y2, (const uint16_t *)px);
		draw_badge(a, (uint16_t *)px);
	}
	if (display_flush_async(a->x1, a->y1, a->x2, a->y2, (const uint16_t *)px, flush_done, disp) < 0)
		flush_done(-1, disp);
	if (!badge.mode || a->y1 > 9)
		frame_copy(a->x1, a->y1, a->x2, a->y2, (const uint16_t *)px);
	if (flush_last)
		fc.frames++;
	if (ks.drawing) {
		ks.flush += gfx_now() - t0;
		ks.px += (uint32_t)lv_area_get_size(a);
		ks.areas++;
	}
}

/* A flush stuck this long is stopped and the whole screen redrawn (display_recover()). */
static void flush_wait(void) {
	while (flushing) {
		struct timespec ts;
		clock_gettime(CLOCK_MONOTONIC, &ts);
		ts.tv_nsec += FLUSH_TIMEOUT_MS * 1000000L;
		ts.tv_sec += ts.tv_nsec / 1000000000L;
		ts.tv_nsec %= 1000000000L;
		if (sem_clockwait(&flush_sem, CLOCK_MONOTONIC, &ts) == 0 || errno != ETIMEDOUT ||
		        !flushing || !display_recover())
			continue;
		flushing = false;
		lv_display_flush_ready(flush_disp);
		redraw_all = true;
	}
}

static void flush_wait_cb(lv_display_t *disp) {
	(void)disp;
	uint32_t t0 = gfx_now();
	bool waited = flushing;
	flush_wait();
	if (waited) {
		uint32_t us = gfx_now() - t0;
		refr.wait += us;
		if (ks.drawing)
			ks.flush += us;
		GFX_ADD_US(GFX_FLUSH_WAIT, us, 0);
	}
	while (sem_trywait(&flush_sem) == 0)
		;
}

int ui_port_direct(int x1, int y1, int x2, int y2, const uint16_t *px) {
	flush_wait_cb(NULL);
	/* Full-screen RGB video has no row gaps. Update the screenshot and
	   switcher cache during the panel DMA, keeping the source lent until done. */
	if (fc.px && !x1 && !y1 && x2 == UI_SCREEN_W - 1 && y2 == UI_SCREEN_H - 1) {
		int ret = display_flush_copy(x1, y1, x2, y2, px, fc.px);
		if (ret < 0)
			frame_stale();
		else
			fc.stale_rows = 0;
		return ret;
	}
	frame_copy(x1, y1, x2, y2, px);
	return display_flush(x1, y1, x2, y2, px);
}

int ui_port_direct_vuy(int x1, int y1, int x2, int y2, const uint32_t *px) {
	flush_wait_cb(NULL);
	frame_stale();
	return display_flush_vuy(x1, y1, x2, y2, px);
}

int ui_port_direct_argb(int x1, int y1, int x2, int y2, const uint32_t *px) {
	flush_wait_cb(NULL);
	frame_stale();
	return display_flush_argb(x1, y1, x2, y2, px);
}

static void slider_in(uint8_t levels, bool start) {
	static const enum ui_slider at[] = {[INPUT_SLIDER_OPEN] = UI_SLIDER_OPEN,
	        [INPUT_SLIDER_CLOSED] = UI_SLIDER_CLOSED,
	        [INPUT_SLIDER_BETWEEN] = UI_SLIDER_BETWEEN};
	enum input_slider position = input_slider_position(levels);
	if (position != INPUT_SLIDER_UNKNOWN)
		ui_appmgr_slider(at[position], start);
}

static void key_in(const struct input_event *ev) {
	if (ev->type == INPUT_SLIDER) {
		slider_in(ev->value, false);
		return;
	}
	if (ev->type < INPUT_PRESS || ev->type > INPUT_LONG)
		return;
	struct fw89_key k = {.type = ev->type, .role = ev->role, .code = ev->key, .repeat_count = ev->value};
	if (ui_core_paused())
		return;
	if (ev->type == INPUT_PRESS)
		LAG_KEY_IN();
	uint32_t in = gfx_now();
	if (ui_test.trace) {
		char path[96];
		ui_front_path(path, sizeof(path));
		if (strncmp(path, "settings/bt-pin", sizeof("settings/bt-pin") - 1) &&
		    strncmp(path, "bt-incoming", sizeof("bt-incoming") - 1))
			printf("ui: key %s %s\n", input_type_name(ev->type),
			        ev->role ? input_role_name(ev->role) : input_key_name(ev->key));
	}
	ui_core_key(&k);
	ks_key(ev, in);
}

void ui_port_bus_in(bool services) {
	struct bus_msg m;
	/* Only what waits now: a sender as fast as this loop would keep the keys and the watchdog's
	   beat out. poll() returns at once for the rest. */
	for (int n = bus ? bus_pending(bus) : 0; n > 0 && bus_poll(bus, &m) >= 0; n--) {
		if (!services && (m.h.kind != BUS_K_EVENT || m.h.type != POWERD_EVT_SCREEN))
			continue;
		if (m.h.kind != BUS_K_REQUEST && m.h.kind != BUS_K_CALL) {
			ui_sdk_bus_in(&m);
			continue;
		}
		if (m.h.type == BUS_REQ_PING)
			bus_reply(bus, &m, 0, m.data, 0);
		else
			bus_reply(bus, &m, -ENOSYS, NULL, 0);
	}
}

#ifdef FW89_DIAGNOSTICS
#include <strings.h>
#define REPLY_SIZE 8192

/* Store jobs use the UI thread to close running modules. Poll while the
 * regular UI loop runs and keep the shell waiting for the final result. */
static int install_command(void) {
	static bool updating;
	const char *path = cmd.argc == 2 ? cmd.argv[1] : "";
	const char *ext = strrchr(path, '.');
	char name[48], why[160] = "";
	unsigned percent;
	const char *step;
	int ret;
	if (!cmd.installing) {
		if (!cmd.upload && (!ext || (strcmp(ext, ".pkg89") && strcasecmp(ext, ".upd89")) ||
		        (strncmp(path, "/data/", 6) && strncmp(path, "/card/", 6)) || strstr(path, "/../"))) {
			snprintf(cmd.reply, REPLY_SIZE, "install: FAIL use /data/ or /card/ FILE.pkg89 or FILE.upd89\n");
			return 2;
		}
		if (updating || fw89_store_job_get(name, sizeof(name), &percent, &step) == 1) {
			snprintf(cmd.reply, REPLY_SIZE, "install: FAIL busy\n");
			return 1;
		}
		if (cmd.upload || !strcasecmp(ext, ".upd89")) {
			const char *reason;
			ret = cmd.upload ? ui_update_install_ram(cmd.upload, &reason) : fw89_update_install(path, &reason);
			updating = !ret;
			snprintf(cmd.reply, REPLY_SIZE, "install: %s%s\n", ret ? "FAIL " : "",
			        ret ? reason : "update starting");
			return ret ? 1 : 0;
		}
		ret = fw89_store_job_start(FW89_STORE_JOB_INSTALL, path);
		if (ret) {
			snprintf(cmd.reply, REPLY_SIZE, "install: FAIL cannot start (%d)\n", ret);
			return 1;
		}
		cmd.installing = true;
	}
	if (fw89_store_job_get(name, sizeof(name), &percent, &step) == 1)
		return 0;
	cmd.installing = false;
	if (fw89_store_job_end(&ret, why, sizeof(why)))
		ret = -EIO;
	snprintf(cmd.reply, REPLY_SIZE, "install: %s %s\n", ret ? "FAIL" : "OK", why);
	return ret ? 1 : 0;
}

static struct {
	bool pending;
	uint16_t *frame;
	const struct input_event *event;
} adb_request;
static pthread_mutex_t adb_lock = PTHREAD_MUTEX_INITIALIZER;

static void adb_event(void) {
	if (!adb_request.pending)
		return;
	if (adb_request.event) {
		key_in(adb_request.event);
	} else {
		// Borrow the frame cache pointer only on the UI thread. Smaller phones create it on demand.
		uint16_t *old = fc.px;
		if (!old || fc.stale_rows) {
			fc.px = adb_request.frame;
			frame_stale();
			lv_obj_invalidate(lv_screen_active());
			lv_refr_now(NULL);
			fc.px = old;
			if (old)
				frame_stale();
		} else
			memcpy(adb_request.frame, old, 2u * UI_SCREEN_W * UI_SCREEN_H);
	}
	adb_request.pending = false;
	pthread_cond_broadcast(&cmd.cv);
}
static void adb_submit(const struct input_event *event, uint16_t *frame) {
	pthread_mutex_lock(&adb_lock);
	pthread_mutex_lock(&cmd.mx);
	adb_request.event = event;
	adb_request.frame = frame;
	adb_request.pending = true;
	ui_port_wake();
	while (adb_request.pending)
		pthread_cond_wait(&cmd.cv, &cmd.mx);
	pthread_mutex_unlock(&cmd.mx);
	pthread_mutex_unlock(&adb_lock);
}
int ui_adb_wake_fd(void) {
	return wake_fd[1];
}
int ui_adb_event(const struct input_event *event) {
	if (!cmd.started)
		return 1;
	adb_submit(event, NULL);
	return 0;
}
uint16_t *ui_adb_frame(unsigned *w, unsigned *h) {
	if (!cmd.started)
		return NULL;
	*w = UI_SCREEN_W;
	*h = UI_SCREEN_H;
	uint16_t *px = calloc(*w * *h, sizeof *px);
	if (px)
		adb_submit(NULL, px);
	return px;
}
#endif

static void command_in(void) {
#ifdef FW89_DIAGNOSTICS
	pthread_mutex_lock(&cmd.mx);
	adb_event();
	pthread_mutex_unlock(&cmd.mx);
#endif
	pthread_mutex_lock(&cmd.mx);
	if (started_pending) {
		ui_core_started();
		started_pending = false;
		pthread_cond_broadcast(&cmd.cv);
	}
	if (cmd.pending) {
#ifdef FW89_DIAGNOSTICS
		if (cmd.reply && !strcmp(cmd.argv[0], "install")) {
			cmd.ret = install_command();
			if (cmd.installing) {
				pthread_mutex_unlock(&cmd.mx);
				return;
			}
		} else if (cmd.reply) {
			ui_console_capture(cmd.reply, REPLY_SIZE);
			cmd.ret = ui_core_command(cmd.argc, cmd.argv);
			ui_console_capture(NULL, 0);
		} else
#endif
			cmd.ret = ui_core_command(cmd.argc, cmd.argv);
		fflush(stdout);
		cmd.pending = false;
		pthread_cond_broadcast(&cmd.cv);
	}
	pthread_mutex_unlock(&cmd.mx);
}

/* Everything LVGL runs on the UI thread's own stack: rendering needs more than the caller has. */
static int setup(void) {
	sem_init(&flush_sem, 0, 0);
#if UI_DENSITY_COMPACT
	struct display_info panel;
	display_get_info(&panel);
	ui_screen_width = panel.width;
	ui_screen_height = panel.height;
#endif
	lv_init();
	lv_tick_set_cb(tick_ms);
	lv_display_t *disp = lv_display_create(UI_SCREEN_W, UI_SCREEN_H);
	if (!disp)
		return -ENOMEM;
	lv_display_set_color_format(disp, LV_COLOR_FORMAT_RGB565);
	lv_display_set_buffers(disp, buf1, buf2, sizeof(buf1), LV_DISPLAY_RENDER_MODE_PARTIAL);
	lv_display_set_flush_cb(disp, flush_cb);
	lv_display_set_flush_wait_cb(disp, flush_wait_cb);
	lv_display_add_event_cb(disp, display_event, LV_EVENT_ALL, NULL);
	if (FRAME_COPY) {
		fc.px = malloc((size_t)UI_SCREEN_W * UI_SCREEN_H * 2);
		frame_stale();
	}

	keys_fd = open("/dev/keys", O_RDONLY | O_NONBLOCK);
	bus = bus_open(BUS_EP_UI, 0);
	if (pipe(wake_fd) == 0) {
		fcntl(wake_fd[0], F_SETFL, O_NONBLOCK);
		fcntl(wake_fd[1], F_SETFL, O_NONBLOCK);
	}
#ifdef FW89_ERASE_DRIVES
	if (ui_format_setup()) {
		if (keys_fd < 0)
			return -ENODEV;
		/* All the setup has of the services: powerd, for the light and the switch-off. */
		if (bus)
			bus_subscribe(bus, BUS_TOPIC_BATTERY);
		sdk_port_init(bus);
		ui_port_lit();
		return 0;
	}
	ui_format_first(keys_fd, bus);
#endif
	if (bus) {
		bus_subscribe(bus, BUS_TOPIC_BATTERY);
		bus_subscribe(bus, BUS_TOPIC_PLAYBACK);
		bus_subscribe(bus, BUS_TOPIC_SETTINGS);
		bus_subscribe(bus, BUS_TOPIC_STORAGE);
		bus_subscribe(bus, BUS_TOPIC_MEDIA);
		bus_subscribe(bus, BUS_TOPIC_TELEPHONY);
		bus_subscribe(bus, BUS_TOPIC_JAVA);
		bus_subscribe(bus, BUS_TOPIC_TIME);
	}
	ui_sdk_start(bus);
	ui_power.starting = true;
#ifdef FW89_DIAGNOSTICS
	ui_core_read_cfg(CFG_DATA);
	ui_core_read_cfg(CFG_CARD);
#endif
	ui_core_init();
#if defined(FW89_SGOLD_FULL) && !defined(FW89_RAMBOOT)
	ui_start_piece();
#endif
	slider_in(input_slider_levels(), true);
	lv_refr_now(disp);
	ui_port_lit();
	/* The boot screen is up before ui_start() returns and the DSP starts: say so then. */
	ui_core_trace();
	return 0;
}

static struct {
	sem_t done;
	int ret;
} start;


/* Bytes waiting in fd (FIONREAD), 0 for none or an error. */
static int readable(int fd) {
	int n = 0;
	return fd >= 0 && ioctl(fd, FIONREAD, (unsigned long)&n) == 0 ? n : 0;
}

/* The watchdog's view of the loop's wait (platform/watchdog.h): a key, a message or a wake
   waiting is work; a ping is a wake. Asked without poll(): the keys device has one poll slot,
   the UI's own. */
static bool wdt_pending(void *ctx) {
	(void)ctx;
	return readable(keys_fd) > 0 || (bus && bus_pending(bus) > 0) || readable(wake_fd[0]) > 0;
}

static void wdt_ping(void *ctx) {
	(void)ctx;
	ui_port_wake();
}

static const struct watchdog_source wdt_source = {wdt_pending, wdt_ping, NULL};

/* When the thread began its present round, in ms and never 0 then; 0 while it waits. */
static atomic_uint round_ms;

bool ui_port_busy(uint32_t ms) {
	uint32_t from = atomic_load(&round_ms);
	return from && lv_tick_get() - from > ms;
}

static void *ui_thread(void *arg) {
	(void)arg;
	start.ret = setup();
	sem_post(&start.done);
	if (start.ret < 0)
		return NULL;
	int wdt = watchdog_register("ui", WDT_TIMEOUT_MS);
	if (wake_fd[0] >= 0)
		watchdog_source(wdt, &wdt_source);
	uint32_t output_at = 0;
	bool output_batch = false;
	for (;;) {
		watchdog_beat(wdt);
		atomic_store(&round_ms, lv_tick_get() | 1u);
		/* Drained before the flag clears (as telephony's status thread). */
		char drain[16];
		while (wake_fd[0] >= 0 && read(wake_fd[0], drain, sizeof(drain)) > 0)
			;
		atomic_store(&wake_pending, false);
#ifdef FW89_CJK_PACKAGE
		ui_cjk_busy(true);
#endif
#ifdef FW89_ICONS_PACKAGE
		if (!ui_core_paused() && !frozen)
			ui_icons_follow();
#endif
#ifdef FW89_ERASE_DRIVES
		if (!frozen && ui_format_pending()) {
			ui_format_run(keys_fd, wdt, bus);
			ui_appmgr_keys_lost();
			slider_in(input_slider_levels(), false);
			continue;
		}
		if (!frozen && keys_fd >= 0 && ui_cut_due()) {
			ui_cut_run(keys_fd, wdt, bus);
			ui_appmgr_keys_lost();
			slider_in(input_slider_levels(), false);
			continue;
		}
#endif
		uint32_t next = LV_NO_TIMER_READY;
		if (redraw_all && !frozen) {
			redraw_all = false;
			lv_obj_invalidate(lv_screen_active());
		}
		if (!ui_core_paused() && !frozen)
			next = lv_timer_handler();
		struct input_event ev;
		bool keyed = false;
		while (keys_fd >= 0 && read(keys_fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
			key_in(&ev);
			keyed = true;
#ifdef FW89_ERASE_DRIVES
			if (ui_format_pending())
				break;
#endif
		}
		/* A key's change is drawn now, not at LVGL's next refresh period after the poll below. */
		bool front = ui_core_new_front();
		if ((front || keyed) && !ui_core_paused() && !frozen)
			lv_refr_now(NULL);
		ui_port_bus_in(true);
		command_in();
		LAG_REPORT();
		uint32_t tick = UI_TICK_NONE;
		if (!ui_core_paused() && !frozen) {
			tick = ui_core_tick();
			ui_core_trace();
		}
		ui_panel_frame_unhold();
		/* Keys, messages, commands and the ticks above may have started timers or invalidated
		   the screen since LVGL last said when it next needs the thread. */
		if (!ui_core_paused() && !frozen)
			next = lv_timer_handler();
#ifdef FW89_CJK_PACKAGE
		ui_cjk_busy(false);
#endif
		/* Until LVGL's next timer (it pauses its refresh and animations when nothing changes),
		   the UI's next tick, or a key, a message or a command: an idle screen waits. A redraw
		   after a stuck flush (redraw_all) comes at once. */
		struct pollfd pfd[4] = {{.fd = keys_fd, .events = POLLIN},
		        {.fd = bus ? bus_fd(bus) : -1, .events = POLLIN},
		        {.fd = wake_fd[0], .events = POLLIN}, {.fd = ui_terminal_fd, .events = POLLIN}};
		uint32_t until = ui_tick_min(next == LV_NO_TIMER_READY ? UI_TICK_NONE : next, tick);
#ifdef FW89_DIAGNOSTICS
		if (cmd.installing)
			until = ui_tick_min(until, 100);
#endif
		/* Leave backpressure on a continuous writer. Otherwise the UI and
		 * writer together can starve the program's other threads. */
		if (output_batch) {
			uint32_t elapsed = lv_tick_elaps(output_at);
			if (ui_terminal_fd < 0 || elapsed >= 30)
				output_batch = false;
			else
				until = ui_tick_min(until, 30 - elapsed);
		}
		if (redraw_all)
			until = 0;
		/* Without the pipe a command can't wake the thread: it looks every 50 ms, as it did. */
		if (wake_fd[0] < 0)
			until = ui_tick_min(until, UI_TICK_ACTIVE);
		int wait = until == UI_TICK_NONE ? -1 : until > INT32_MAX ? INT32_MAX : (int)until;
		if (wait != 0)
			watchdog_idle(wdt);
		atomic_store(&round_ms, 0);
		if (poll(pfd, ui_terminal_fd >= 0 && !output_batch ? 4 : 3, wait) > 0 && pfd[3].revents) {
			output_at = lv_tick_get();
			output_batch = true;
			fw89_app_post(ui_terminal_listener);
		}
	}
	return NULL;
}

int ui_start(void) {
	int ret = display_init();
	if (ret < 0)
		return ret;
	sem_init(&start.done, 0, 0);
	pthread_attr_t attr;
	pthread_t thread;
	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, STACK_SIZE);
	ret = pthread_create(&thread, &attr, ui_thread, NULL);
	pthread_attr_destroy(&attr);
	if (ret != 0)
		return -ret;
	pthread_setname_np(thread, "ui");
	while (sem_wait(&start.done) < 0 && errno == EINTR)
		;
	if (start.ret < 0)
		return start.ret;
	cmd.started = true;
	return 0;
}

void ui_started(void) {
	if (!cmd.started)
		return;
	pthread_mutex_lock(&cmd.mx);
	started_pending = true;
	ui_port_wake();
	while (started_pending)
		pthread_cond_wait(&cmd.cv, &cmd.mx);
	pthread_mutex_unlock(&cmd.mx);
}

static pthread_mutex_t submit_lock = PTHREAD_MUTEX_INITIALIZER;
static int submit_command(int argc, char *argv[], char *reply, struct ui_upload *upload) {
	if (!cmd.started) {
		printf("%s: FAIL the UI is not running\n", argv[0]);
		return -1;
	}
	pthread_mutex_lock(&submit_lock);
	pthread_mutex_lock(&cmd.mx);
#ifdef FW89_DIAGNOSTICS
	cmd.reply = reply;
	cmd.upload = upload;
#else
	(void)reply;
	(void)upload;
#endif
	cmd.argc = argc;
	cmd.argv = argv;
	cmd.pending = true;
	ui_port_wake();
	while (cmd.pending)
		pthread_cond_wait(&cmd.cv, &cmd.mx);
	int ret = cmd.ret;
	pthread_mutex_unlock(&cmd.mx);
	pthread_mutex_unlock(&submit_lock);
	return ret;
}
int ui_command(int argc, char *argv[]) {
	return submit_command(argc, argv, NULL, NULL);
}
#ifdef FW89_DIAGNOSTICS
static int adb_submit_command(int argc, char *argv[], struct ui_upload *upload) {
	char *reply = calloc(REPLY_SIZE, 1);
	if (!reply)
		return -ENOMEM;
	int rc = submit_command(argc, argv, reply, upload);
	fputs(reply, stdout);
	free(reply);
	return rc;
}
int ui_adb_command(int argc, char *argv[]) {
	return adb_submit_command(argc, argv, NULL);
}
int ui_adb_install(struct ui_upload *upload) {
	char *args[] = {"install"};
	return adb_submit_command(1, args, upload);
}
#endif

void ui_pause(void) {
	char a0[] = "ui-pause", a1[] = "quiet";
	char *argv[] = {a0, a1};
	if (cmd.started)
		ui_command(2, argv);
	/* LVGL returns before its last area has left by DMA; the caller wants the display free. */
	flush_wait();
}
