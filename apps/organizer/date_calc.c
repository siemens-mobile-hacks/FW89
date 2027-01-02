/* SPDX-License-Identifier: MIT */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <fw89/clock.h>
#include "date.h"
#include <fw89/timer.h>
#include <fw89/ui.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct calculator {
	int first, last, days;
	bool shift;
	char from[16], to[16], offset[16], result[32];
};

static void format_date(int day, char *out, size_t cap) {
	int year, month, date;
	pim_parts(day, &year, &month, &date);
	snprintf(out, cap, "%02d.%02d.%04d", date, month, year);
}

static void row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct calculator *c = fw89_app_data(fw89_screen_app(s));
	const char *labels[] = {"utility.mode", "utility.date_from",
	        c->shift ? "utility.days_offset" : "utility.date_to", "utility.result"};
	const char *values[] = {fw89_tr(c->shift ? "utility.date_shift" : "utility.date_difference"),
	        c->from, c->shift ? c->offset : c->to, c->result};
	r->label = fw89_tr(labels[i]);
	r->second_line = values[i];
	r->tail = i == 3 ? FW89_ROW_TAIL_NONE : FW89_ROW_TAIL_ARROW;
}

static void build(fw89_screen *s) {
	struct calculator *c = fw89_app_data(fw89_screen_app(s));
	format_date(c->first, c->from, sizeof(c->from));
	format_date(c->last, c->to, sizeof(c->to));
	snprintf(c->offset, sizeof(c->offset), "%+d", c->days);
	int target = c->first + c->days;
	if (!c->shift)
		fw89_trn("utility.days", abs(c->last - c->first), c->result, sizeof(c->result));
	else if (target >= pim_date(1900, 1, 1) && target <= pim_date(2200, 12, 31))
		format_date(target, c->result, sizeof(c->result));
	else
		snprintf(c->result, sizeof(c->result), "%s", fw89_tr("utility.out_of_range"));
	fw89_screen_set_title(s, fw89_tr("date_calc.name"));
	fw89_screen_set_list(s, 4, FW89_ROW_DOUBLE, row, 0);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void mode(fw89_screen *s, int choice) {
	if (choice < 0)
		return;
	struct calculator *c = fw89_app_data(fw89_screen_app(s));
	c->shift = choice != 0;
	fw89_screen_rebuild(s);
}

static bool edit(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	struct calculator *c = fw89_app_data(fw89_screen_app(s));
	unsigned field = (unsigned)(uintptr_t)fw89_screen_data(s);
	if (field == 2 && c->shift) {
		char *end;
		long value = strtol(text, &end, 10);
		if (end == text || *end || value < -110000 || value > 110000) {
			*why = fw89_tr("utility.invalid_number");
			return false;
		}
		c->days = value;
	} else {
		int day = pim_parse_date(text);
		if (day == PIM_NO_DATE) {
			*why = fw89_tr("utility.invalid_date");
			return false;
		}
		if (field == 1)
			c->first = day;
		else
			c->last = day;
	}
	return true;
}

static void activate(fw89_screen *s, unsigned i) {
	fw89_app *app = fw89_screen_app(s);
	struct calculator *c = fw89_app_data(app);
	if (!i) {
		const char *choices[] = {fw89_tr("utility.date_difference"), fw89_tr("utility.date_shift")};
		fw89_sheet(s, fw89_tr("utility.mode"), choices, 2, c->shift, mode);
	} else if (i < 3) {
		bool offset = i == 2 && c->shift, narrow = fw89_theme_size(FW89_SIZE_SCREEN_W) < 200;
		struct fw89_editor_definition ed = {
		        .title = fw89_tr(offset   ? "utility.days_offset"
		                         : narrow ? "cal.date"
		                                  : "tools.date_format"),
		        .text = i == 1   ? c->from
		                : offset ? c->offset
		                         : c->to,
		        .max_characters = offset ? 7 : 10,
		        .start_with_digits = true,
		        .done = edit};
		fw89_editor_push(app, &ed, (void *)(uintptr_t)i);
	} else if (fw89_clipboard_set_text(c->result)) {
		fw89_error_show(fw89_tr("tools.failed"));
	} else {
		fw89_toast_show(fw89_tr("tools.calc_copied"), FW89_ICON_CHECK);
	}
}

static void close_tool(fw89_screen *s) {
	fw89_app *app = fw89_screen_app(s);
	free(fw89_app_data(app));
	fw89_app_set_data(app, NULL);
}
static const struct fw89_screen_definition screen = {
        .destroy = close_tool, .id = "date-calc", .build = build, .row_chosen = activate};

static int create(fw89_app *app) {
	struct calculator *c = calloc(1, sizeof(*c));
	if (!c)
		return -ENOMEM;
	struct fw89_date_time now;
	fw89_clock_get(&now);
	c->first = c->last = pim_date(now.year, now.month, now.day);
	c->days = 1;
	fw89_app_set_data(app, c);
	if (fw89_screen_push(app, &screen, NULL))
		return 0;
	free(c);
	fw89_app_set_data(app, NULL);
	return -ENOMEM;
}

const struct fw89_app_definition fw89_app_date_calc = {.id = "date_calc",
        .name = "date_calc.name",
        .icon = FW89_ICON_CALENDAR_PLUS,
        .create = create};
