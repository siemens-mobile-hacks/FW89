/* SPDX-License-Identifier: MIT */
/*
 * The UI's core, the same on the phones and in the host tests: start-up, the keys, the console
 * commands and the trace. ui/port calls these from its loop (port_nuttx.c) or the host test
 * runner does (test/host/ui).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <platform/lagtrace.h>

#include "ui/core.h"
#include "ui/port.h"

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
	else if (!ui_test.noanim || ui_power.starting)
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

void ui_core_tick(void) {
	ui_appmgr_tick();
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

static const char *const commands[] = {"ui-state", "test-cfg", "ui-status", "ui-alert", "ui-bench",
        "ui-pause", "ui-resume", "wallpaper", "app-start-bench", "app-relink"};

bool ui_core_paused(void) {
	return paused;
}

/* An app with a console command of its own (struct fw89_app_def.command): "fw89 <id> ...". */
static const struct fw89_app_def *app_command(const char *id) {
	for (unsigned i = 0; fw89_app_table[i]; i++)
		if (fw89_app_table[i]->command && !strcmp(fw89_app_table[i]->id, id))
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
		if (fw89_app_table[i]->command && index-- == 0)
			return fw89_app_table[i]->id;
	return NULL;
}

void ui_command_help(void) {
	printf("UI: sys");
	for (unsigned i = 0; i < sizeof(commands) / sizeof(commands[0]); i++)
		printf(" %s", commands[i]);
	printf("\nApps:");
	for (unsigned i = 0; fw89_app_table[i]; i++)
		if (fw89_app_table[i]->command)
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
		        {"none", UI_SYS_NONE},
		};
		unsigned i = 0;
		while (i < sizeof(alerts) / sizeof(alerts[0]) &&
		        (argc < 2 || strcmp(argv[1], alerts[i].name)))
			i++;
		if (i == sizeof(alerts) / sizeof(alerts[0]))
			return fail(cmd, "usage",
			        "low-battery N | battery-empty N | pin | boot | shutdown [1] | restart [1] | charging | none");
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
	if (!strcmp(cmd, "app-start-bench")) {
		if (ui_start_bench(argc > 1 ? (unsigned)atoi(argv[1]) : 0) < 0)
			return fail(cmd, "already running", NULL);
		printf("app-start-bench: OK\n");
		return 0;
	}
	if (!strcmp(cmd, "app-relink")) {
		int n = ui_relink_test();
		if (n < 0)
			return fail(cmd, "can't start", NULL);
		printf("app-relink: OK %d modules\n", n);
		return 0;
	}
	const struct fw89_app_def *app = app_command(cmd);

	if (app) {
		fw89_app *a = ui_app_running(cmd);

		if (!a) {
			if (fw89_app_start(cmd, NULL) < 0)
				return fail(cmd, "can't start", NULL);
			a = ui_app_running(cmd);
		}
		/* A packaged app's command is its package's, loaded now. */
		if (!a->def->command || a->def->command == ui_package_command)
			return fail(cmd, "can't start", NULL);
		return a->def->command(a, argc - 1, argv + 1);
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
