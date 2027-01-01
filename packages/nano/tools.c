/* SPDX-License-Identifier: MIT */
#include "port.h"
#include <fw89/fw89.h>
#include <stdlib.h>
#include <string.h>

enum tool {
	TOOL_SAVE_GAME,
	TOOL_LOAD_GAME,
	TOOL_FIND,
	TOOL_NARROW,
	TOOL_BASELINE,
	TOOL_CHANGED,
	TOOL_SAME,
	TOOL_GREW,
	TOOL_SHRANK,
	TOOL_SELECT,
	TOOL_WRITE,
	TOOL_FREEZE,
	TOOL_CODE,
	TOOL_CLEAR,
	TOOL_TOOLS
};
static const char *const labels[] = {"Save state", "Load state", "Find integer", "Narrow search",
        "Record baseline", "Changed", "Unchanged", "Increased", "Decreased", "Next match",
        "Write once", "Freeze value", "Add hex code", "Clear codes"};

static void describe(fw89_screen *s, unsigned i, struct fw89_row *r) {
	struct game *g = fw89_screen_data(s);
	r->label = labels[i];
	static char value[48];
	if (i == TOOL_SELECT) {
		if (!g->count) {
			r->second_line = "No matches";
			return;
		}
		nj_u4 offset = g->offsets[g->index], v = 0;
		nj_vm_cheat_read(g->parked, offset, (nj_u1 *)&v, 4);
		snprintf(value, sizeof(value), "%u/%u @%x = %d", (unsigned)g->index + 1, (unsigned)g->count,
		        (unsigned)offset, (int)v);
		r->second_line = value;
		r->second_line_scrolls = true;
	} else if (i == TOOL_WRITE || i == TOOL_FREEZE || i == TOOL_CODE)
		r->second_line = "May corrupt the game";
	else if (i == TOOL_FIND)
		r->second_line = "32-bit, first 1024";
	else if (i == TOOL_BASELINE)
		r->second_line = g->baseline ? "Replace snapshot" : "For change searches";
}
static void build_tools(fw89_screen *s) {
	struct game *g = fw89_screen_data(s);
	fw89_screen_set_title(s, "Nano tools");
	fw89_screen_set_list(s, g->cheats ? TOOL_TOOLS : 2, FW89_ROW_DOUBLE, describe, 0);
	fw89_screen_set_softkeys(s, NULL, FW89_ICON_PLAY, fw89_app_translate(fw89_screen_app(s), "ui.back"));
}
static bool submit(fw89_screen *s, const char *text, const char **why, void *context) {
	(void)context;
	struct game *g = fw89_screen_data(s);
	nj_vm *vm = g->parked;
	*why = "Invalid value";
	if (g->tool == TOOL_CODE)
		return nj_vm_cheat_add(vm, text) >= 0;
	char *end;
	long long n = strtoll(text, &end, 10);
	if (end == text || *end || n < INT32_MIN || n > INT32_MAX)
		return false;
	nj_u4 value = n;
	nj_u1 *bytes = (nj_u1 *)&value;
	if (g->tool == TOOL_FIND) {
		g->count = nj_vm_cheat_find(vm, bytes, 4, 4, g->offsets, 1024);
	} else if (g->tool == TOOL_NARROW) {
		g->count = nj_vm_cheat_filter(vm, g->offsets, g->count, bytes, 4, g->offsets);
	} else {
		nj_u4 offset = g->offsets[g->index];
		if (g->tool == TOOL_WRITE)
			return nj_vm_cheat_write(vm, offset, bytes, 4);
		char code[32];
		snprintf(code, sizeof(code), "%x:%02x%02x%02x%02x", (unsigned)offset, bytes[0], bytes[1],
		        bytes[2], bytes[3]);
		return nj_vm_cheat_add(vm, code) >= 0;
	}
	g->index = 0;
	return true;
}
static void choose_tool(fw89_screen *s, unsigned i) {
	struct game *g = fw89_screen_data(s);
	nj_vm *vm = g->parked;
	if (i == TOOL_SAVE_GAME || i == TOOL_LOAD_GAME) {
		pthread_mutex_lock(&g->mutex);
		g->action = i == TOOL_SAVE_GAME ? SAVE : LOAD;
		pthread_mutex_unlock(&g->mutex);
		fw89_screen_pop(s);
		return;
	}
	if ((i == TOOL_WRITE || i == TOOL_FREEZE || i == TOOL_NARROW || i == TOOL_SELECT) &&
	        !g->count) {
		fw89_toast_show("Find a value first", FW89_ICON_NONE);
		return;
	}
	if (i == TOOL_SELECT)
		g->index = (g->index + 1) % g->count;
	else if (i == TOOL_CLEAR)
		nj_vm_cheat_clear(vm);
	else if (i == TOOL_BASELINE) {
		nj_u4 len = nj_vm_cheat_snapshot(vm, NULL, 0);
		void *p = realloc(g->baseline, len);
		if (!p) {
			fw89_toast_show("Not enough memory", FW89_ICON_NONE);
			return;
		}
		g->baseline = p;
		g->length = nj_vm_cheat_snapshot(vm, p, len);
		g->count = g->index = 0;
	} else if (i >= TOOL_CHANGED && i <= TOOL_SHRANK) {
		if (!g->baseline) {
			fw89_toast_show("Record a baseline first", FW89_ICON_NONE);
			return;
		}
		g->count = g->count ? nj_vm_cheat_filter_changed(vm, g->offsets, g->count, g->baseline,
		                              g->length, 4, i - TOOL_CHANGED, g->offsets, 1024)
		                    : nj_vm_cheat_scan_changed(vm, g->baseline, g->length, 4,
		                              i - TOOL_CHANGED, g->offsets, 1024);
		g->index = 0;
	} else {
		g->tool = i;
		struct fw89_editor_definition def = {.title = labels[i],
		        .text = "",
		        .max_characters = 48,
		        .start_with_digits = true,
		        .done = submit};
		fw89_editor_push(fw89_screen_app(s), &def, g);
		return;
	}
	fw89_list_refresh_visible_rows(s);
}
static void resume_game(fw89_screen *s) {
	struct game *g = fw89_screen_data(s);
	pthread_mutex_lock(&g->mutex);
	g->tools = false;
	g->parked = NULL;
	pthread_mutex_unlock(&g->mutex);
}
const struct fw89_screen_definition nano_tools = {
        .id = "tools", .build = build_tools, .row_chosen = choose_tool, .destroy = resume_game};
