/* SPDX-License-Identifier: MIT */
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <fw89/fw89.h>
#include "operation.h"
#include "view.h"
#include "decimal.h"

static struct calc c;
static bool extended, save_memory;
static unsigned selected;
enum {
	EQUAL_CELL = 4
};
static const enum calc_op basic[] = {CALC_ADD, CALC_SUB, CALC_MUL, CALC_DIV, CALC_EQUAL,
        CALC_PERCENT, CALC_RECIPROCAL, CALC_SIGN, CALC_RESET};
static const enum calc_op advanced[] = {CALC_ADD, CALC_SUB, CALC_MUL, CALC_DIV, CALC_EQUAL,
        CALC_PERCENT, CALC_RECIPROCAL, CALC_SIGN, CALC_SQRT, CALC_SQUARE, CALC_EXP, CALC_RESET,
        CALC_MS, CALC_MR, CALC_MPLUS, CALC_MC};

static bool preferences_path(char out[128]) {
	return !fw89_fs_app_path("calculator", "prefs", out, 128);
}

/* The line's end is written last. One that can't be read is kept. */
static bool complete(const char *tmp, void *ctx) {
	(void)ctx;
	char data[96];
	int fd = open(tmp, O_RDONLY);
	if (fd < 0)
		return true;
	ssize_t n = read(fd, data, sizeof(data));
	close(fd);
	return n < 0 || (n > 0 && data[n - 1] == '\n');
}

static void read_preferences(char data[96]) {
	char path[128];
	*data = 0;
	if (!preferences_path(path))
		return;
	int fd = fw89_fs_open(path, complete, NULL);
	if (fd < 0)
		return;
	ssize_t n = read(fd, data, 95);
	close(fd);
	data[n > 0 ? n : 0] = 0;
}

static void load(void) {
	extended = false;
	save_memory = true;
	c = (struct calc){0};
	calc_reset(&c);
	selected = EQUAL_CELL;
	char data[96];
	read_preferences(data);
	calc_preferences(data, &extended, &save_memory, &c);
}

static bool save(void) {
	char path[128], data[96];
	char memory[32];
	decimal(memory, save_memory && c.memory_valid ? c.memory : 0.0, 17);
	int n = snprintf(data, sizeof(data), "1 %u %u %u %s\n", (unsigned)extended,
	        (unsigned)save_memory, (unsigned)(save_memory && c.memory_valid), memory);
	if (preferences_path(path) && !fw89_fs_replace(path, data, n))
		return true;
	fw89_error(fw89_tr("tools.failed"));
	return false;
}

static void build(fw89_screen *s) {
	static const char *const errors[] = {
	        NULL, "tools.calc_zero", "tools.calc_domain", "tools.calc_range"};
	fw89_title(s, fw89_tr("calculator.name"));
	fw89_title_pill(s, c.memory_valid ? "M" : NULL);
	fw89_softkeys(s, fw89_tr("ui.options"), FW89_ICON_CHECK, fw89_tr("tools.calc_delete"));
	bool square = fw89_ui_size(FW89_SIZE_SCREEN_H) == fw89_ui_size(FW89_SIZE_SCREEN_W);
	if (square)
		fw89_screen_style(s, FW89_SCREEN_NO_PAD);
	fw89_el root = fw89_panel(s, square && extended ? FW89_GAP_0 : FW89_GAP_XS);
	fw89_el display =
	        fw89_el_box(s, root, FW89_EL_CARD | FW89_EL_FILL | FW89_EL_COMPACT, FW89_GAP_0);
	bool full = fw89_ui_size(FW89_SIZE_SCREEN_W) >= 240;
	int history = full ? 2 : square && extended ? 0 : 1;
	for (int i = history - 1; i >= 0; --i)
		fw89_el_text(s, display, FW89_EL_END | FW89_EL_DATA, FW89_TEXT_CAPTION, FW89_C_TEXT2,
		        c.history[i][0] ? c.history[i] : " ");
	char pending[CALC_NUMBER + 12] = " ";
	if (c.pending) {
		char a[CALC_NUMBER];
		calc_format(c.accumulator, a);
		snprintf(pending, sizeof(pending), "%s %s", a, calc_symbol(c.pending));
	}
	fw89_el_text(s, display, FW89_EL_END, FW89_TEXT_CAPTION, FW89_C_ACCENT, pending);
	const char *value = c.error ? fw89_tr(errors[c.error]) : c.input;
	size_t len = strlen(value);
	int style = c.error                   ? FW89_TEXT_BODY_STRONG
	            : len <= (full ? 12 : 7)  ? FW89_TEXT_HEADLINE
	            : len <= (full ? 17 : 10) ? FW89_TEXT_TITLE
	                                      : FW89_TEXT_BODY_STRONG;
	fw89_el_text(s, display, FW89_EL_END | FW89_EL_DATA, style,
	        c.error ? FW89_C_DANGER : FW89_C_TEXT, value);
	unsigned side = extended ? 4 : 3;
	const enum calc_op *ops = extended ? advanced : basic;
	for (unsigned y = 0; y < side; y++) {
		fw89_el row = fw89_el_box(s, root, FW89_EL_ROW | FW89_EL_FILL, FW89_GAP_XS);
		for (unsigned x = 0; x < side; x++) {
			unsigned pos = y * side + x;
			bool active = pos == selected;
			unsigned flags = FW89_EL_CARD | FW89_EL_GROW | FW89_EL_CENTER;
			if (!full)
				flags |= FW89_EL_COMPACT;
			fw89_el cell = fw89_el_box(s, row, flags | (active ? FW89_EL_ACTIVE : 0), FW89_GAP_0);
			int key_style = full && ops[pos] != CALC_SQRT ? FW89_TEXT_BODY_STRONG
			                                              : FW89_TEXT_CAPTION_STRONG;
			fw89_el_text(s, cell, FW89_EL_CENTER, key_style,
			        active ? FW89_C_ON_ACCENT : FW89_C_TEXT, calc_symbol(ops[pos]));
		}
	}
}

static void execute(struct calc *state, enum calc_action action, unsigned value) {
	struct calc_request request = {*state, action, value};
	calc_execute(&request);
	*state = request.state;
}

static void operate(enum calc_op op) {
	double old_memory = c.memory;
	bool old_valid = c.memory_valid;
	execute(&c, CALC_APPLY, op);
	if (save_memory && (old_memory != c.memory || old_valid != c.memory_valid) && !save()) {
		c.memory = old_memory;
		c.memory_valid = old_valid;
	}
}

static bool export_value(char out[CALC_NUMBER]) {
	if (c.error)
		return false;
	struct calc result = c;
	/* Export the active operand without completing a pending calculation. */
	result.pending = result.last_op = CALC_NONE;
	execute(&result, CALC_APPLY, CALC_EQUAL);
	if (result.error)
		return false;
	strcpy(out, result.input);
	return true;
}

static void copy(const char *text) {
	if (fw89_copy_text(text))
		fw89_error(fw89_tr("tools.failed"));
	else
		fw89_toast(fw89_tr("tools.calc_copied"), FW89_ICON_CHECK);
}

static bool editor_done(fw89_screen *s, const char *value, const char **why) {
	(void)s;
	if (fw89_copy_text(value)) {
		*why = fw89_tr("tools.failed");
		return false;
	}
	fw89_toast(fw89_tr("tools.calc_copied"), FW89_ICON_CHECK);
	return true;
}

static void options(fw89_screen *s, int choice) {
	char value[CALC_NUMBER];
	switch (choice) {
		case MODE: {
			extended = !extended;
			if (!save())
				extended = !extended;
			selected = EQUAL_CELL;
			break;
		}
		case MEMORY_STORE:
			operate(CALC_MS);
			break;
		case MEMORY_RECALL:
			operate(CALC_MR);
			break;
		case MEMORY_CLEAR:
			operate(CALC_MC);
			break;
		case PERSIST:
			save_memory = !save_memory;
			if (!save())
				save_memory = !save_memory;
			break;
		case RESET:
			execute(&c, CALC_APPLY, CALC_RESET);
			break;
		case COPY:
		case EDIT:
		case NOTE:
			if (!export_value(value)) {
				fw89_error(fw89_tr("tools.math_error"));
				return;
			}
			if (choice == COPY)
				copy(value);
			else if (choice == NOTE) {
				if (fw89_app_start("notes", value))
					fw89_error(fw89_tr("tools.failed"));
			} else {
				struct fw89_editor_def ed = {.title = fw89_tr("tools.calc_edit"),
				        .text = value,
				        .max = 250,
				        .done = editor_done};
				fw89_editor_push(fw89_screen_app(s), &ed, NULL);
			}
			return;
		default:
			return;
	}
	fw89_screen_rebuild(s);
}

static void show_options(
        fw89_screen *s, bool scientific, bool keep, void (*choose)(fw89_screen *, int)) {
	const char *items[] = {fw89_tr(scientific ? "tools.calc_basic" : "tools.calc_extended"),
	        fw89_tr("tools.calc_ms"), fw89_tr("tools.calc_mr"), fw89_tr("tools.calc_mc"),
	        fw89_tr("tools.calc_copy"), fw89_tr("tools.calc_edit"), fw89_tr("tools.calc_note"),
	        fw89_tr(keep ? "tools.calc_session_memory" : "tools.calc_keep_memory"),
	        fw89_tr("tools.calc_reset")};
	fw89_sheet(s, fw89_tr("ui.options"), items, sizeof(items) / sizeof(*items), 0, choose);
}

static bool key(fw89_screen *s, const struct fw89_key *k) {
	if (k->role == FW89_ROLE_SOFT_RIGHT && k->type == FW89_KEY_LONG) {
		execute(&c, CALC_CLEAR, 0);
		fw89_screen_rebuild(s);
		return true;
	}
	bool direction = k->role == FW89_ROLE_LEFT || k->role == FW89_ROLE_RIGHT ||
	                 k->role == FW89_ROLE_UP || k->role == FW89_ROLE_DOWN;
	if (k->type != FW89_KEY_PRESS && !(direction && k->type == FW89_KEY_REPEAT))
		return false;
	int digit = fw89_key_digit(k);
	unsigned side = extended ? 4 : 3;
	if (digit >= 0)
		execute(&c, CALC_DIGIT, digit);
	else if (k->code == FW89_KC_STAR)
		execute(&c, CALC_DOT, 0);
	else if (k->code == FW89_KC_HASH)
		execute(&c, CALC_APPLY, CALC_SIGN);
	else {
		switch (k->role) {
			case FW89_ROLE_LEFT:
				if (selected % side)
					--selected;
				break;
			case FW89_ROLE_RIGHT:
				if (selected % side + 1 < side)
					++selected;
				break;
			case FW89_ROLE_UP:
				if (selected >= side)
					selected -= side;
				break;
			case FW89_ROLE_DOWN:
				if (selected + side < side * side)
					selected += side;
				break;
			case FW89_ROLE_CENTER:
				operate((extended ? advanced : basic)[selected]);
				break;
			case FW89_ROLE_SOFT_RIGHT:
				execute(&c, CALC_DELETE, 0);
				break;
			case FW89_ROLE_SOFT_LEFT:
				show_options(s, extended, save_memory, options);
				return true;
			default:
				return false;
		}
	}
	fw89_screen_rebuild(s);
	return true;
}

static const struct fw89_screen_def def = {.id = "calc", .build = build, .key = key};
static int create(fw89_app *app) {
	load();
	return fw89_screen_push(app, &def, NULL) ? 0 : -ENOMEM;
}
const struct fw89_app_def fw89_app_calculator = {.id = "calculator",
        .name = "calculator.name",
        .icon = FW89_ICON_CALCULATOR,
        .create = create};
