/* SPDX-License-Identifier: MIT */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <fw89/ui.h>
#include "decimal.h"
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct unit {
	const char *symbol, *localized;
	double scale, offset;
};

#define UNIT(symbol, scale) {symbol, NULL, scale, 0}
#define NAMED(key, scale)   {NULL, "utility." key, scale, 0}
static const struct unit length[] = {NAMED("mm", .001), NAMED("cm", .01), NAMED("m", 1),
        NAMED("km", 1000), UNIT("in", .0254), UNIT("ft", .3048), UNIT("yd", .9144),
        UNIT("mi", 1609.344)};
static const struct unit mass[] = {NAMED("mg", .001), NAMED("g", 1), NAMED("kg", 1000),
        UNIT("oz", 28.349523125), UNIT("lb", 453.59237)};
static const struct unit temperature[] = {
        {"°C", NULL, 1, 0}, {"°F", NULL, 5.0 / 9, -160.0 / 9}, {"K", NULL, 1, -273.15}};
static const struct unit area[] = {NAMED("m2", 1), NAMED("ha", 10000), NAMED("km2", 1e6),
        UNIT("ft²", .09290304), UNIT("acre", 4046.8564224)};
static const struct unit volume[] = {NAMED("ml", .001), NAMED("l", 1), NAMED("m3", 1000),
        UNIT("fl oz (US)", .0295735295625), UNIT("gal (US)", 3.785411784)};
static const struct unit speed[] = {
        NAMED("mps", 1), NAMED("kmph", 1 / 3.6), UNIT("mph", .44704), UNIT("kn", 1852.0 / 3600)};
static const struct unit data[] = {NAMED("byte", 1), UNIT("kB", 1e3), UNIT("MB", 1e6),
        UNIT("GB", 1e9), UNIT("KiB", 1024), UNIT("MiB", 1048576), UNIT("GiB", 1073741824)};

#define CATEGORY(name) {"utility." #name, name, sizeof(name) / sizeof(*name)}
static const struct {
	const char *name;
	const struct unit *units;
	unsigned count;
} categories[] = {CATEGORY(length), CATEGORY(mass), CATEGORY(temperature), CATEGORY(area),
        CATEGORY(volume), CATEGORY(speed), CATEGORY(data)};

struct converter {
	unsigned category, from, to;
	double value;
	char number[44], result[52];
};

static const char *symbol(const struct unit *unit) {
	return unit->localized ? fw89_tr(unit->localized) : unit->symbol;
}

static double convert(const struct converter *c) {
	const struct unit *units = categories[c->category].units;
	const struct unit *from = &units[c->from], *to = &units[c->to];
	return (c->value * from->scale + from->offset - to->offset) / to->scale;
}

static void row(fw89_screen *s, unsigned index, struct fw89_row *r) {
	struct converter *c = fw89_app_data(fw89_screen_app(s));
	const struct unit *units = categories[c->category].units;
	const char *labels[] = {
	        "utility.category", "utility.from", "utility.to", "utility.amount", "utility.result"};
	r->label = fw89_tr(labels[index]);
	r->kind = FW89_ROW_DOUBLE;
	r->tail = index == 4 ? FW89_ROW_TAIL_NONE : FW89_ROW_TAIL_ARROW;
	const char *values[] = {fw89_tr(categories[c->category].name), symbol(&units[c->from]),
	        symbol(&units[c->to]), c->number, c->result};
	r->second_line = values[index];
}

static void build(fw89_screen *s) {
	struct converter *c = fw89_app_data(fw89_screen_app(s));
	double result = convert(c);
	decimal(c->number, c->value, 12);
	if (isfinite(result)) {
		char text[32];
		decimal(text, result, 12);
		snprintf(c->result, sizeof(c->result), "%s %s", text,
		        symbol(&categories[c->category].units[c->to]));
	} else
		snprintf(c->result, sizeof(c->result), "%s", fw89_tr("utility.out_of_range"));
	fw89_screen_set_title(s, fw89_tr("converter.name"));
	fw89_screen_set_list(s, 5, FW89_ROW_DOUBLE, row, 0);
	fw89_screen_set_softkeys(s, fw89_tr("utility.swap"), FW89_ICON_CHECK, fw89_tr("ui.back"));
}

static void category(fw89_screen *s, int choice) {
	if (choice < 0)
		return;
	struct converter *c = fw89_app_data(fw89_screen_app(s));
	c->category = choice;
	c->from = 0;
	c->to = 1;
	fw89_screen_rebuild(s);
}

static void unit(fw89_screen *s, int choice) {
	if (choice < 0)
		return;
	struct converter *c = fw89_app_data(fw89_screen_app(s));
	if (fw89_list_focused_row(s) == 1)
		c->from = choice;
	else
		c->to = choice;
	fw89_screen_rebuild(s);
}

static bool amount(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	char buf[48];
	snprintf(buf, sizeof(buf), "%s", text);
	char *comma = strchr(buf, ',');
	if (comma)
		*comma = '.';
	char *end;
	errno = 0;
	double value = strtod(buf, &end);
	if (errno || end == buf || *end || !isfinite(value) ||
	        strspn(buf, "0123456789-+.eE") != strlen(buf)) {
		*why = fw89_tr("utility.invalid_number");
		return false;
	}
	struct converter *c = fw89_app_data(fw89_screen_app(s));
	c->value = value;
	return true;
}

static void activate(fw89_screen *s, unsigned index) {
	fw89_app *app = fw89_screen_app(s);
	struct converter *c = fw89_app_data(app);
	const char *labels[12];
	if (index == 0) {
		unsigned count = sizeof(categories) / sizeof(*categories);
		for (unsigned i = 0; i < count; i++)
			labels[i] = fw89_tr(categories[i].name);
		fw89_sheet(s, fw89_tr("utility.category"), labels, count, c->category, category);
	} else if (index < 3) {
		unsigned count = categories[c->category].count;
		for (unsigned i = 0; i < count; i++)
			labels[i] = symbol(&categories[c->category].units[i]);
		fw89_sheet(s, fw89_tr(index == 1 ? "utility.from" : "utility.to"), labels, count,
		        index == 1 ? c->from : c->to, unit);
	} else if (index == 3) {
		struct fw89_editor_definition ed = {.title = fw89_tr("utility.amount"),
		        .text = c->number,
		        .max_characters = 24,
		        .start_with_digits = true,
		        .done = amount};
		fw89_editor_push(app, &ed, NULL);
	} else if (isfinite(convert(c))) {
		char text[40];
		decimal(text, convert(c), 12);
		if (fw89_clipboard_set_text(text))
			fw89_error_show(fw89_tr("tools.failed"));
		else
			fw89_toast_show(fw89_tr("tools.calc_copied"), FW89_ICON_CHECK);
	}
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	if (k->type != FW89_KEY_PRESS || k->role != FW89_KEY_ROLE_SOFT_LEFT)
		return false;
	struct converter *c = fw89_app_data(fw89_screen_app(s));
	double value = convert(c);
	if (isfinite(value)) {
		unsigned from = c->from;
		c->from = c->to;
		c->to = from;
		c->value = value;
		fw89_screen_rebuild(s);
	}
	return true;
}

static void close_tool(fw89_screen *s) {
	fw89_app *app = fw89_screen_app(s);
	free(fw89_app_data(app));
	fw89_app_set_data(app, NULL);
}
static const struct fw89_screen_definition screen = {
        .destroy = close_tool, .id = "converter", .build = build, .row_chosen = activate, .key = key};

static int create(fw89_app *app) {
	struct converter *c = calloc(1, sizeof(*c));
	if (!c)
		return -ENOMEM;
	*c = (struct converter){.from = 2, .to = 1, .value = 1};
	fw89_app_set_data(app, c);
	if (fw89_screen_push(app, &screen, NULL))
		return 0;
	free(c);
	fw89_app_set_data(app, NULL);
	return -ENOMEM;
}

const struct fw89_app_definition fw89_app_converter = {
        .id = "converter", .name = "converter.name", .icon = FW89_ICON_ARROWS_LEFT_RIGHT, .create = create};
