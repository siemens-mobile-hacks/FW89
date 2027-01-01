/* SPDX-License-Identifier: MIT */
/*
 * The icon packs' drawing and choice (ui/theme/icons.c), for test/ui/icon-art.walk: "ui icon_art
 * STEP". The linker's wrappers see each picture drawn or decoded, and keep the settings in
 * TEST_SETTINGS_DIR.
 */
#include <fw89/system/settings.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/fw89.h>
#include <fw89/system/icon_packs.h>
#include <fw89/settings.h>

#include "settings/settings.h"
#include "ui/core.h"
#include "ui/icon_pack.h"

#define ICON_PX 24
#define LATE_MS 80 /* a turn of the animations' timer and one of the display's */

static lv_obj_t *icon;
static uint32_t started;
static struct {
	uint32_t at;
	unsigned red;
} drawn[64];
static unsigned ndrawn, decoded;
/* From the slow_from-th picture decoded on, each takes slow_ms; the broken-th can't be. 0: none. */
static unsigned slow_ms, slow_from, broken;
static uint32_t skew;
static lv_tick_get_cb_t runner_tick;

static uint32_t tick(void) {
	return runner_tick() + skew;
}

struct settings *__real_settings_open(
        const struct settings_ns *ns, const char *dir, struct bus *bus);
struct settings *__wrap_settings_open(
        const struct settings_ns *ns, const char *dir, struct bus *bus);
struct settings *__wrap_settings_open(
        const struct settings_ns *ns, const char *dir, struct bus *bus) {
	(void)dir;
	return __real_settings_open(ns, TEST_SETTINGS_DIR, bus);
}

int __real_ui_pack_pixels(const struct ui_pack *p, const struct ui_pack_item *it, uint8_t *out);
int __wrap_ui_pack_pixels(const struct ui_pack *p, const struct ui_pack_item *it, uint8_t *out);
int __wrap_ui_pack_pixels(const struct ui_pack *p, const struct ui_pack_item *it, uint8_t *out) {
	decoded++;
	if (slow_from && decoded >= slow_from)
		skew += slow_ms;
	if (decoded == broken)
		return -EIO;
	return __real_ui_pack_pixels(p, it, out);
}

void __real_lv_draw_image(lv_layer_t *l, const lv_draw_image_dsc_t *d, const lv_area_t *at);
void __wrap_lv_draw_image(lv_layer_t *l, const lv_draw_image_dsc_t *d, const lv_area_t *at);
void __wrap_lv_draw_image(lv_layer_t *l, const lv_draw_image_dsc_t *d, const lv_area_t *at) {
	const lv_image_dsc_t *im = d->src;
	if (icon && ndrawn < sizeof(drawn) / sizeof(drawn[0])) {
		uint32_t now = lv_tick_get();
		/* The display is drawn in strips: a picture across two is one drawing. */
		if (!ndrawn || drawn[ndrawn - 1].at != now)
			drawn[ndrawn++].at = now;
		drawn[ndrawn - 1].red = im->data[1] >> 3; /* RGB565, low byte first */
	}
	__real_lv_draw_image(l, d, at);
}

static int bad(const char *what, unsigned got, unsigned want) {
	printf("icon_art: FAIL %s: %u, not %u\n", what, got, want);
	return -1;
}

static void show(const char *app) {
	if (icon) {
		ui_app_icon_stop(icon);
		lv_obj_delete(icon);
	}
	ndrawn = 0;
	icon = ui_app_icon(lv_layer_top(), app, ICON_PX, UI_C_MENU_ICON);
	lv_refr_now(NULL);
}

static int still(const char *app, unsigned red) {
	show(app);
	unsigned got = ndrawn ? drawn[0].red : 0;
	return got == red ? 0 : bad(app, got, red);
}

static int install(const char *path) {
	struct fw89_icon_install *in;
	int ret = fw89_icon_install_open(path, &in);
	if (ret)
		return bad("install", (unsigned)-ret, 0);
	while ((ret = fw89_icon_install_step(in)) >= 0 && ret < 1000)
		;
	fw89_icon_install_close(in);
	return ret < 0 ? ret : fw89_icon_pack_select(FW89_ICONS_APPS, "test.moving");
}

static int play(const char *app) {
	show(app);
	if (!icon)
		return bad(app, 0, 1);
	ndrawn = 0;
	started = lv_tick_get();
	unsigned before = decoded;
	ui_app_icon_play(icon, app);
	return decoded - before <= 1 ? 0 : bad("decoded at once", decoded - before, 1);
}

/* A tile that is no app, such as a page of Settings, has a pack's picture but nothing to play. */
static int play_none(const char *app) {
	show(app);
	if (!icon)
		return bad(app, 0, 1);
	ndrawn = 0;
	ui_app_icon_play(icon, NULL);
	return 0;
}

/* Each frame has its time, 1/fps, and one drawing; the still picture follows once. */
static int played(unsigned frames, unsigned fps) {
	for (unsigned i = 0; i < ndrawn; i++) {
		unsigned due = i * 1000 / fps, at = drawn[i].at - started;
		unsigned red = i < frames ? i + 1 : 31;
		printf("icon_art: picture %u at %u ms, due at %u\n", drawn[i].red, at, due);
		if (drawn[i].red != red)
			return bad("picture", drawn[i].red, red);
		if (at + 1 < due || at > due + LATE_MS + 2 * slow_ms)
			return bad("time", at, due);
	}
	return ndrawn == frames + 1 ? 0 : bad("drawings", ndrawn, frames + 1);
}

/* The first frames, then the still picture. With none, it wasn't drawn again. */
static int ended(unsigned frames) {
	unsigned want = frames ? frames + 1 : 0;
	for (unsigned i = 0; i < ndrawn && i < want; i++)
		if (drawn[i].red != (i < frames ? i + 1 : 31))
			return bad("picture", drawn[i].red, i < frames ? i + 1 : 31);
	return ndrawn == want ? 0 : bad("drawings", ndrawn, want);
}

/* How many pictures were decoded since the last time; any number without want. */
static int count_decoded(const char *want) {
	unsigned got = decoded;
	decoded = 0;
	return !want[0] || got == (unsigned)atoi(want) ? 0 : bad("decoded", got, (unsigned)atoi(want));
}

/* Whether the settings file has the text. */
static bool stored(const char *text) {
	static char buf[8192];
	FILE *f = fopen(TEST_SETTINGS_DIR "/system", "rb");
	size_t n = f ? fread(buf, 1, sizeof(buf), f) : 0, len = strlen(text);
	if (f)
		fclose(f);
	for (size_t i = 0; i + len <= n; i++)
		if (!memcmp(buf + i, text, len))
			return true;
	return false;
}

/* A start whose chosen pack and scheme can't be loaded. */
static int missing(void) {
	int ret = ui_icons_store(FW89_ICONS_SYSTEM, "test.lost");
	if (!ret)
		ret = ui_theme_store("user.lost/dark");
	ui_icons_load(FW89_ICONS_SYSTEM, "test.lost");
	ui_theme_load("user.lost/dark");
	return ret;
}

/* A pack of the image: in the list, can be exported, not deleted or replaced. */
static int in_image(const char *id) {
	char path[256], copy[256];
	struct fw89_icon_pack_info info;
	struct fw89_icon_install *in;
	snprintf(path, sizeof(path), ICONS_ROM_DIR "/%s.7cicons", id);
	int ret = fw89_icon_pack_info(id, &info);
	if (ret || !fw89_icon_pack_in_image(id))
		return bad("info", (unsigned)-ret, 0);
	bool found = false;
	for (unsigned i = 0; i < fw89_icon_pack_count(info.group); i++)
		found |= !strcmp(fw89_icon_pack_id(info.group, i), id);
	if (!found)
		return bad("listed", 0, 1);
	if ((ret = fw89_icon_pack_delete(id)) != -EPERM)
		return bad("delete", (unsigned)-ret, EPERM);
	if ((ret = fw89_icon_install_open(path, &in)) != -EPERM)
		return bad("install", (unsigned)-ret, EPERM);
	if ((ret = fw89_icon_pack_export(id, TEST_SETTINGS_DIR, copy, sizeof(copy))))
		return bad("export", (unsigned)-ret, 0);
	ret = fw89_icon_pack_file_info(copy, &info);
	return ret || strcmp(info.id, id) ? bad("copy", (unsigned)-ret, 0) : 0;
}

/* Large icons that FW89 doesn't draw itself, as an app from elsewhere may: from the package, or the
   menu's in the middle without it. */
static const uint16_t large_icons[] = {FW89_ICON_BELL, FW89_ICON_BELL | FW89_ICON_FILL,
        FW89_ICON_CALCULATOR, FW89_ICON_KEY_HOLD | FW89_ICON_FILL};

static int large(const char *how) {
	static lv_obj_t *box;
	if (box)
		lv_obj_delete(box);
	box = NULL;
	if (!strcmp(how, "gone"))
		return 0;
	bool there = !strcmp(how, "package");
	if (!there && rename(ICONS_ROM_DIR "/large.icons", ICONS_ROM_DIR "/large.away"))
		return bad("rename", (unsigned)errno, 0);
	box = ui_box(lv_layer_top());
	lv_obj_set_size(box, UI_SCREEN_W, UI_SCREEN_H);
	ui_set_bg(box, UI_C_BG, LV_OPA_COVER);
	lv_obj_set_flex_flow(box, LV_FLEX_FLOW_ROW_WRAP);
	int wrong = 0;
	for (unsigned i = 0; i < sizeof(large_icons) / sizeof(large_icons[0]); i++) {
		/* As fw89_element_set_icon changes one: from the image's, and back. */
		lv_obj_t *l = ui_icon(box, FW89_ICON_USER, UI_IS_HERO, UI_C_ACCENT);
		ui_icon_set(l, large_icons[i]);
		wrong += !ui_icon_lost[0];
		wrong += (lv_obj_get_style_text_font(l, 0) == ui_icon_font(UI_IS_HERO)) != there;
	}
	lv_obj_t *own = ui_icon(box, large_icons[0], UI_IS_HERO, UI_C_ACCENT);
	ui_icon_set(own, FW89_ICON_USER);
	ui_icon_lost[0] = '\0';
	if (!there && rename(ICONS_ROM_DIR "/large.away", ICONS_ROM_DIR "/large.icons"))
		return bad("rename", (unsigned)errno, 0);
	return wrong ? bad("large icons", (unsigned)wrong, 0) : 0;
}

static int command(fw89_app *app, int argc, char *argv[]) {
	const char *step = argv[0], *arg = argc > 1 ? argv[1] : "";
	unsigned n = argc > 2 ? (unsigned)atoi(argv[2]) : 0;
	(void)app;
	if (!strcmp(step, "install"))
		return install(arg);
	if (!strcmp(step, "play"))
		return play(arg);
	if (!strcmp(step, "play-none"))
		return play_none(arg);
	if (!strcmp(step, "played"))
		return played((unsigned)atoi(arg), n);
	if (!strcmp(step, "ended"))
		return ended((unsigned)atoi(arg));
	if (!strcmp(step, "decoded"))
		return count_decoded(arg);
	if (!strcmp(step, "leave")) {
		ui_app_icon_stop(icon);
		return 0;
	}
	if (!strcmp(step, "slow") || !strcmp(step, "broken")) {
		slow_ms = step[0] == 's' ? (unsigned)atoi(arg) : 0;
		slow_from = n;
		broken = step[0] == 'b' ? (unsigned)atoi(arg) : 0;
		decoded = 0;
		return 0;
	}
	if (!strcmp(step, "large"))
		return large(arg);
	if (!strcmp(step, "still"))
		return still(arg, n);
	if (!strcmp(step, "in-image"))
		return in_image(arg);
	if (!strcmp(step, "select"))
		return fw89_icon_pack_select(FW89_ICONS_APPS, arg);
	if (!strcmp(step, "missing"))
		return missing();
	if (!strcmp(step, "reset"))
		return fw89_system_setting_reset_all();
	if (!strcmp(step, "stored"))
		return stored(arg) ? 0 : bad(arg, 0, 1);
	if (!strcmp(step, "gone"))
		return stored(arg) ? bad(arg, 1, 0) : 0;
	return -1;
}

static void build(fw89_screen *s) {
	fw89_screen_set_title(s, "Icons");
}

static int create(fw89_app *app) {
	static const struct fw89_screen_definition def = {.id = "main", .build = build};
	if (!runner_tick) {
		runner_tick = lv_tick_get_cb();
		lv_tick_set_cb(tick);
	}
	return fw89_screen_push(app, &def, NULL) ? 0 : -1;
}

const struct fw89_app_definition fw89_app_icon_art = {
        .id = "icon_art", .name = "about.name", .create = create, .console_command = command};
