/* SPDX-License-Identifier: MIT */
/* A MIDlet's own options (D74, D68): "Centre on screen", "Scale to screen", "Game size" and "Phone
   name", kept with fw89_java_set_options() and read when it starts. */
#include <fw89/system/app.h>
#include <fw89/system/ui.h>
#include <fw89/system/java.h>
#include <stdio.h>

#include "apps.h"

static struct {
	struct java_jar jar;
	struct fw89_java_options opt;
	unsigned background;
} g;

/* The sizes of "Game size", each holding the one before: the screens of the phones most games were
   written for. The page offers those the screen holds. */
static const uint16_t sizes[][2] = {{128, 128}, {128, 160}, {132, 176}, {176, 220}};

enum {
	O_CENTRE,
	O_SCALE,
	O_SIZE,
	O_PLATFORM,
	O_BACKGROUND,
	O_COUNT
};

static const struct {
	const char *title;
	uint8_t count;
	const char *names[5]; /* in the order of the option's enum */
} options[O_COUNT] = {
        [O_CENTRE] = {"j2me.centre", 3, {"j2me.centre_auto", "j2me.centre_on", "j2me.centre_off"}},
        [O_SCALE] = {"j2me.scale", 5,
                {"j2me.scale_fit", "j2me.scale_smooth", "j2me.scale_integer", "j2me.scale_fill",
                        "j2me.scale_off"}},
        [O_BACKGROUND] = {"j2me.background", 3,
                {"j2me.run_hidden", "j2me.delay_hidden", "j2me.pause_hidden"}},
        [O_SIZE] = {.title = "j2me.game_size"},
        [O_PLATFORM] = {"j2me.platform", 3,
                {"j2me.platform_auto", "j2me.platform_fw89", "j2me.platform_siemens"}},
};

static unsigned choices(unsigned o) {
	if (o != O_SIZE)
		return options[o].count;
	unsigned n = 0;
	while (n < sizeof(sizes) / sizeof(sizes[0]) &&
	        sizes[n][0] <= fw89_theme_size(FW89_SIZE_SCREEN_W) &&
	        sizes[n][1] <= fw89_theme_size(FW89_SIZE_SCREEN_H))
		n++;
	return n;
}

/* The option's choice now; for a size that isn't in the list, choices(). */
static unsigned chosen(unsigned o) {
	if (o == O_BACKGROUND)
		return g.background;
	unsigned v = o == O_CENTRE ? g.opt.centre : o == O_SCALE ? g.opt.scale : g.opt.platform;
	if (o != O_SIZE)
		return v < options[o].count ? v : 0;
	for (v = 0; v < choices(o); v++)
		if (g.opt.w == sizes[v][0] && g.opt.h == sizes[v][1])
			break;
	return v;
}

static const char *size_text(char *buf, size_t len, unsigned w, unsigned h) {
	snprintf(buf, len, "%ux%u", w, h);
	return buf;
}

/* --- One option's choices ------------------------------------------------------------------- */

static unsigned option_of(fw89_screen *s) {
	return (unsigned)(uintptr_t)fw89_screen_data(s);
}

static void choice_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static char size[16];
	unsigned o = option_of(s);
	r->label = o == O_SIZE ? size_text(size, sizeof(size), sizes[i][0], sizes[i][1])
	                       : fw89_tr(options[o].names[i]);
	r->tail = FW89_ROW_TAIL_RADIO;
	r->on = chosen(o) == i;
}

static void choice_build(fw89_screen *s) {
	unsigned o = option_of(s), focus = chosen(o);
	fw89_screen_set_title(s, fw89_tr(options[o].title));
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_CHECK, fw89_tr("ui.back"));
	fw89_screen_set_list(s, choices(o), FW89_ROW_SINGLE, choice_row, focus < choices(o) ? focus : 0);
}

static void choice_activate(fw89_screen *s, unsigned row) {
	unsigned o = option_of(s);
	if (o == O_BACKGROUND) {
		if (fw89_java_background_set(g.jar.name, row))
			fw89_error_show(fw89_tr("j2me.options_failed"));
		else
			g.background = row;
		fw89_list_set_focused_row(s, row);
		return;
	}
	if (o == O_CENTRE) {
		g.opt.centre = (uint8_t)row;
	} else if (o == O_SCALE) {
		g.opt.scale = (uint8_t)row;
	} else if (o == O_PLATFORM) {
		g.opt.platform = (uint8_t)row;
	} else {
		/* Choosing a size turns centring on: that is what the size is for. */
		g.opt.w = sizes[row][0];
		g.opt.h = sizes[row][1];
		g.opt.centre = FW89_JAVA_CENTRE_ON;
	}
	if (fw89_java_set_options(g.jar.name, &g.opt) != 0)
		fw89_error_show(fw89_tr("j2me.options_failed"));
	fw89_list_set_focused_row(s, row);
}

#define CHOICE(id_) {.id = id_, .build = choice_build, .row_chosen = choice_activate}
static const struct fw89_screen_definition choice_defs[O_COUNT] = {
        [O_CENTRE] = CHOICE("midlet-centre"),
        [O_SCALE] = CHOICE("midlet-scale"),
        [O_SIZE] = CHOICE("midlet-size"),
        [O_BACKGROUND] = CHOICE("midlet-background"),
        [O_PLATFORM] = CHOICE("midlet-platform"),
};

/* --- The list of them ----------------------------------------------------------------------- */

static void opt_row(fw89_screen *s, unsigned i, struct fw89_row *r) {
	static char size[16];
	(void)s;
	r->tail = FW89_ROW_TAIL_ARROW;
	r->label = fw89_tr(options[i].title);
	r->second_line = i == O_SIZE ? size_text(size, sizeof(size), g.opt.w, g.opt.h)
	                     : fw89_tr(options[i].names[chosen(i)]);
	if ((i == O_SCALE && g.opt.centre == FW89_JAVA_CENTRE_OFF) ||
	        (i == O_SIZE && g.opt.centre != FW89_JAVA_CENTRE_ON))
		r->dimmed = true;
}

static void opt_build(fw89_screen *s) {
	fw89_title_data(s, g.jar.title);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_NONE, fw89_tr("ui.back"));
	fw89_screen_set_list(s, O_COUNT, FW89_ROW_DOUBLE, opt_row, 0);
}

static void opt_activate(fw89_screen *s, unsigned row) {
	fw89_screen_push(fw89_screen_app(s), &choice_defs[row], (void *)(uintptr_t)row);
}

static const struct fw89_screen_definition opt_def = {
        .id = "midlet-options", .build = opt_build, .row_chosen = opt_activate};

void java_options_show(fw89_app *app, const struct java_jar *jar) {
	g.jar = *jar;
	fw89_java_get_options(jar->name, &g.opt);
	g.background = fw89_java_background_get(jar->name);
	fw89_screen_push(app, &opt_def, NULL);
}
