/* SPDX-License-Identifier: MIT */
/*
 * Cell monitor (doc/gsm-cell-monitor.md): the GSM cell and layer 1 live, a line per value,
 * read through the SDK every SACCH multiframe (fw89_cell_get) and shown as the same lines the
 * console's "fw89 cellmon" prints (fw89_cell_line). Open it from Menu → Developer
 * or with the console command.
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <fw89/fw89.h>

#define UPDATE_MS 480u /* a SACCH multiframe */

static struct fw89_cell cell;
static char values[16u + FW89_CELL_NEIGH_MAX][FW89_CELL_VALUE_MAX];
static unsigned rows; /* of the list as it was built */
static fw89_timer *timer;
static fw89_screen *shown;

/* The lines now. With the radio off the cell stays empty and every line says so. */
static void read_cell(void) {
	int err = fw89_cell_get(&cell);

	(void)err;
	for (unsigned i = 0; i < fw89_cell_rows(&cell); i++) {
		const char *label;
		if (!fw89_cell_line(&cell, i, &label, values[i], sizeof(values[i])))
			break;
	}
}

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	(void)s;
	const char *label;

	r->kind = FW89_ROW_DOUBLE;
	r->flags = FW89_ROW_KV | FW89_ROW_DATA2;
	if (fw89_cell_line(&cell, i, &label, values[i], sizeof(values[i]))) {
		r->label = label;
		r->sub = values[i];
	}
}

static void refresh(void *ctx) {
	fw89_screen *s = ctx;

	read_cell();
	if (fw89_cell_rows(&cell) != rows)
		fw89_screen_rebuild(s); /* the neighbours' rows come and go */
	else
		fw89_list_refresh(s);
}

static void monitor_build(fw89_screen *s) {
	fw89_title(s, fw89_tr("cellmon.name"));
	read_cell();
	rows = fw89_cell_rows(&cell);
	fw89_list(s, rows, -1, row, 0);
	fw89_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
	shown = s;
	if (!timer)
		timer = fw89_timer_start(fw89_screen_app(s), UPDATE_MS, true, refresh, s);
}

static void monitor_destroy(fw89_screen *s) {
	(void)s;
	fw89_timer_stop(timer);
	timer = NULL;
	shown = NULL;
}

static const struct fw89_screen_def monitor_def = {
        .id = "cellmon", .build = monitor_build, .destroy = monitor_destroy};

static int cellmon_create(fw89_app *app) {
	return fw89_screen_push(app, &monitor_def, NULL) ? 0 : -ENOMEM;
}

/* fw89 cellmon: the lines on the console, for tests and logs; the screen shows the same. */
static int cellmon_command(fw89_app *app, int argc, char *argv[]) {
	(void)app;
	(void)argc;
	(void)argv;
	struct fw89_cell c;
	char value[FW89_CELL_VALUE_MAX];
	int err = fw89_cell_get(&c);

	if (err == 0 || err == -ENOTCONN) {
		for (unsigned i = 0; i < fw89_cell_rows(&c); i++) {
			const char *label;
			if (fw89_cell_line(&c, i, &label, value, sizeof(value)))
				printf("cellmon: %s: %s\n", label, value);
		}
	} else
		printf("cellmon: %d\n", err);
	fflush(stdout);
	return 0;
}

const struct fw89_app_def fw89_app_cellmon = {
        .id = "cellmon",
        .name = "cellmon.name",
        .status = "cellmon.status",
        .icon = FW89_ICON_DEVICE_MOBILE,
        .create = cellmon_create,
        .command = cellmon_command,
        .menu_hidden = true,
};
