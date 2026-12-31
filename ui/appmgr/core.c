/* SPDX-License-Identifier: MIT */
/*
 * The UI's core, the same on the phones and in the host tests: start-up, the keys, the console
 * commands and the trace. ui/port calls these from its loop (port_nuttx.c) or the host test
 * runner does (test/host/ui).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/system/target.h>
#include <platform/lagtrace.h>

#include "ui/core.h"
#include "ui/port.h"
#include "ui_fonts.h"
#ifdef FW89_CJK_PACKAGE
#include "ui/cjk_font.h"
#endif

static bool dirty = true, paused;
static unsigned releases, printed_releases = ~0u;
static char printed_path[96];

void ui_changed(void) {
	dirty = true;
	if (LAG_UPDATE_DUE())
		LAG_MARK(LAG_UPDATE);
}

void ui_core_init(void) {
	lv_obj_t *root = ui_root();
	lv_obj_remove_style_all(root);
	lv_obj_set_scrollable(root, false);
	ui_set_bg(root, UI_C_BG, LV_OPA_COVER);
	ui_sdk_status_events();
	ui_appmgr_init();
	if (ui_power.charge_mode)
		ui_sysmodal_show(UI_SYS_CHARGING, 0);
	else if (!ui_test.noanim || ui_power.starting || ui_power.alarm_mode)
		ui_sysmodal_show(UI_SYS_BOOT, 0);
	else
		ui_power_pending_alert();
	ui_power_inhibit(ui_test.hold);
}

void ui_core_started(void) {
	ui_power.starting = false;
	ui_sdk_started();
	if (ui_test.noanim && ui_sysmodal_get() == UI_SYS_BOOT)
		ui_boot_done();
}

lv_obj_t *ui_root(void) {
	return lv_screen_active();
}

void ui_core_key(const struct fw89_key *k) {
	if (ui_power_key(k))
		ui_appmgr_key(k);
	if (k->type == FW89_KEY_RELEASE)
		releases++;
}

uint32_t ui_core_tick(void) {
	ui_history_tick();
	uint32_t next = ui_appmgr_tick();
	ui_power_rest();
	return next;
}

uint32_t ui_tick_until(uint32_t at) {
	if (ui_test.hold)
		return UI_TICK_NONE;
	int32_t left = (int32_t)(at - ui_ms());
	return left > 0 ? (uint32_t)left : 0;
}

/* Prints "ui: shown <path> keys <n>" once the screen shows the result of the last key. */
void ui_core_trace(void) {
	char path[96];
	if (!ui_test.trace)
		return;
	ui_front_path(path, sizeof(path));
	if (!dirty && releases == printed_releases && !strcmp(path, printed_path))
		return;
	lv_refr_now(NULL);
	printf("ui: shown %s keys %u\n", path, releases);
	fflush(stdout);
	dirty = false;
	printed_releases = releases;
	snprintf(printed_path, sizeof(printed_path), "%s", path);
}

static const char *const commands[] = {"ui-state", "ui-text", "test-cfg", "ui-status", "ui-alert", "ui-bench",
        "ui-pause", "ui-resume", "wallpaper", "app-open", "app-start-bench", "app-relink", "ui-cjk"};

bool ui_core_paused(void) {
	return paused;
}

/* An app with a console command of its own (struct fw89_app_definition.command): "fw89 <id> ...". */
static const struct fw89_app_definition *app_command(const char *id) {
	for (unsigned i = 0; fw89_app_table[i]; i++)
		if (fw89_app_table[i]->console_command && !strcmp(fw89_app_table[i]->id, id))
			return fw89_app_table[i];
	return NULL;
}

const char *ui_command_at(unsigned index) {
	if (!index)
		return "sys";
	index--;
	unsigned n = sizeof(commands) / sizeof(commands[0]);
	if (index < n)
		return commands[index];
	index -= n;
	for (unsigned i = 0; fw89_app_table[i]; i++)
		if (fw89_app_table[i]->console_command && index-- == 0)
			return fw89_app_table[i]->id;
	return NULL;
}

void ui_command_help(void) {
	printf("UI: sys");
	for (unsigned i = 0; i < sizeof(commands) / sizeof(commands[0]); i++)
		printf(" %s", commands[i]);
	printf("\nApps:");
	for (unsigned i = 0; fw89_app_table[i]; i++)
		if (fw89_app_table[i]->console_command)
			printf(" %s", fw89_app_table[i]->id);
	printf("\n");
}

int ui_is_command(const char *name) {
	if (!strcmp(name, "sys"))
		return 1;
	for (unsigned i = 0; i < sizeof(commands) / sizeof(commands[0]); i++)
		if (!strcmp(name, commands[i]))
			return 1;
	return app_command(name) != NULL;
}

static int fail(const char *cmd, const char *why, const char *arg) {
	printf("%s: FAIL %s%s%s\n", cmd, why, arg ? " " : "", arg ? arg : "");
	return -1;
}

static int command(int argc, char *argv[]);

static bool in_command;

bool ui_in_command(void) {
	return in_command;
}

int ui_core_command(int argc, char *argv[]) {
	in_command = true;
	int ret = command(argc, argv);
	in_command = false;
	ui_power_inhibit(ui_test.hold || paused);
	return ret;
}

static int command(int argc, char *argv[]) {
	const char *bad = NULL, *cmd = argv[0];
	char path[96];
	if (!strcmp(cmd, "sys"))
		return ui_sys_command(argc, argv);
	if (!strcmp(cmd, "ui-state")) {
		ui_front_path(path, sizeof(path));
		printf("ui-state: %s keys %u\n", path, releases);
		return 0;
	}
	if (!strcmp(cmd, "ui-text")) {
		const fw89_screen *f = ui_front();
		printf("ui-text: %s\n", f->def->id);
		printf("%s\n", f->body == UI_BODY_TEXT && f->text ? f->text : "");
		printf("ui-text: OK\n");
		return 0;
	}
	if (!strcmp(cmd, "test-cfg")) {
		if (ui_test_set(argc - 1, argv + 1, &bad) < 0)
			return fail(cmd, "bad", bad);
		if (ui_test.noanim && ui_sysmodal_get() == UI_SYS_BOOT)
			ui_sysmodal_close();
		ui_rebuild_all();
		printf("test-cfg: OK\n");
		return 0;
	}
	if (!strcmp(cmd, "ui-status")) {
		bool charging = ui_status.charging;
		if (ui_status_set(argc - 1, argv + 1, &bad) < 0)
			return fail(cmd, "bad", bad);
		if (ui_status.charging != charging)
			ui_charger_changed();
		ui_sdk_status_events();
		ui_status_changed();
		printf("ui-status: OK\n");
		return 0;
	}
	if (!strcmp(cmd, "ui-alert")) {
		int v = argc > 2 ? (int)strtol(argv[2], NULL, 10) : 0;
		if (argc >= 2 && !strcmp(argv[1], "restart")) {
			ui_shutdown_show(true, v);
			printf("ui-alert: OK\n");
			return 0;
		}
		if (argc > 2 && !strcmp(argv[1], "error")) {
			/* One word, "_" for a space: the walks and the console split their lines. */
			for (char *c = argv[2]; *c; c++)
				if (*c == '_')
					*c = ' ';
			ui_error_show(argv[2]);
			printf("ui-alert: OK\n");
			return 0;
		}
		static const struct {
			const char *name;
			enum ui_sysmodal m;
		} alerts[] = {
		        {"low-battery", UI_SYS_LOW_BATTERY},
		        {"battery-empty", UI_SYS_BATTERY_EMPTY},
		        {"pin", UI_SYS_PIN},
		        {"boot", UI_SYS_BOOT},
		        {"shutdown", UI_SYS_SHUTDOWN},
		        {"charging", UI_SYS_CHARGING},
		        {"alarm-ask", UI_SYS_ALARM_ASK},
		        {"none", UI_SYS_NONE},
		};
		unsigned i = 0;
		while (i < sizeof(alerts) / sizeof(alerts[0]) &&
		        (argc < 2 || strcmp(argv[1], alerts[i].name)))
			i++;
		if (i == sizeof(alerts) / sizeof(alerts[0]))
			return fail(cmd, "usage",
			        "low-battery N | battery-empty N | pin | boot | shutdown [1] | restart [1] | "
			        "charging | alarm-ask | "
			        "error TEXT | none");
		if (alerts[i].m == UI_SYS_NONE)
			ui_sysmodal_close();
		else
			ui_sysmodal_show(alerts[i].m, v);
		printf("ui-alert: OK\n");
		return 0;
	}
	if (!strcmp(cmd, "ui-pause")) {
		paused = true;
		if (argc < 2)
			printf("ui-pause: OK\n");
		return 0;
	}
	if (!strcmp(cmd, "ui-resume")) {
		paused = false;
		ui_appmgr_keys_lost();
		lv_obj_invalidate(lv_layer_top());
		ui_rebuild_all();
		printf("ui-resume: OK\n");
		return 0;
	}
	if (!strcmp(cmd, "wallpaper")) {
		if (argc != 2)
			return fail(cmd, "usage", "PATH | default");
		int err = ui_wallpaper_set(strcmp(argv[1], "default") ? argv[1] : NULL);
		if (err < 0) {
			printf("wallpaper: FAIL %d\n", err);
			return -1;
		}
		printf("wallpaper: OK\n");
		return 0;
	}
	if (!strcmp(cmd, "ui-bench")) {
		ui_bench();
		return 0;
	}
	if (!strcmp(cmd, "app-open")) {
		if (argc < 2 || argc > 3)
			return fail(cmd, "usage", "ID [ARG]");
		const char *id = argv[1], *arg = argc > 2 ? argv[2] : NULL;
		const struct fw89_settings_page *page = arg ? NULL : ui_moved_app(id);
		if (page) {
			id = page->app;
			arg = page->arg;
		}
		if (fw89_app_start(id, arg))
			return fail(cmd, "can't start", argv[1]);
		printf("app-open: OK\n");
		return 0;
	}
	if (!strcmp(cmd, "app-start-bench")) {
		if (ui_start_bench(argc > 1 ? (unsigned)atoi(argv[1]) : 0) < 0)
			return fail(cmd, "already running", NULL);
		printf("app-start-bench: OK\n");
		return 0;
	}
	if (!strcmp(cmd, "ui-cjk")) {
		/* The CJK fallback's state (D131) and widths of a kanji, a Hangul syllable and an arrow
		   in the body font: a placeholder box is narrower than a glyph. "show" puts them on
		   the top layer, "hide" takes them away. */
		static lv_obj_t *label;
		if (argc > 1 && !strcmp(argv[1], "show") && !label) {
			label = lv_label_create(lv_layer_top());
			lv_obj_set_style_text_font(label, UI_FONT_BODY, 0);
			lv_obj_set_style_bg_opa(label, LV_OPA_COVER, 0);
			lv_obj_set_style_bg_color(label, lv_color_white(), 0);
			lv_obj_set_style_text_color(label, lv_color_black(), 0);
			/* "日本語 한국어 → 中文" */
			lv_label_set_text(label, "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E \xED\x95\x9C\xEA\xB5\xAD"
			                         "\xEC\x96\xB4 \xE2\x86\x92 \xE4\xB8\xAD\xE6\x96\x87");
			lv_obj_align(label, LV_ALIGN_CENTER, 0, 0);
		} else if (argc > 1 && !strcmp(argv[1], "hide") && label) {
			lv_obj_delete(label);
			label = NULL;
		}
#ifdef FW89_CJK_PACKAGE
		const char *state = ui_cjk_state();
#else
		const char *state = "builtin";
#endif
		printf("ui-cjk: %s 65e5=%u d55c=%u 2192=%u 1f600=%u\n", state,
		        lv_font_get_glyph_width(UI_FONT_BODY, 0x65E5, 0),
		        lv_font_get_glyph_width(UI_FONT_BODY, 0xD55C, 0),
		        lv_font_get_glyph_width(UI_FONT_BODY, 0x2192, 0),
		        lv_font_get_glyph_width(UI_FONT_BODY, 0x1F600, 0));
		return 0;
	}
	if (!strcmp(cmd, "app-relink")) {
		int n = ui_relink_test();
		if (n < 0)
			return fail(cmd, "can't start", NULL);
		printf("app-relink: OK %d modules\n", n);
		return 0;
	}
	const struct fw89_app_definition *app = app_command(cmd);

	if (app) {
		fw89_app *a = ui_app_running(cmd);

		if (!a) {
			if (fw89_app_start(cmd, NULL) < 0)
				return fail(cmd, "can't start", NULL);
			a = ui_app_running(cmd);
		}
		/* A packaged app's command is its package's, loaded now. */
		if (!a->def->console_command || a->def->console_command == ui_package_command)
			return fail(cmd, "can't start", NULL);
		return a->def->console_command(a, argc - 1, argv + 1);
	}
	return fail(cmd, "unknown command", NULL);
}

/* Reads a test configuration file: KEY=VALUE lines, # comments. Missing file: nothing. */
void ui_core_read_cfg(const char *path) {
	FILE *f = fopen(path, "r");
	char line[96];
	if (!f)
		return;
	while (fgets(line, sizeof(line), f)) {
		char *p = line, *argv[1];
		const char *bad;
		line[strcspn(line, "\r\n")] = '\0';
		while (*p == ' ' || *p == '\t')
			p++;
		if (!*p || *p == '#')
			continue;
		argv[0] = p;
		if (ui_test_set(1, argv, &bad) < 0)
			printf("ui: %s: bad line %s\n", path, bad);
	}
	fclose(f);
}
