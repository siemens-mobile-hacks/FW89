/* SPDX-License-Identifier: MIT */
/*
 * The Calculator's file (apps/organizer/calculator.c) after a power cut in a save, its right softkey
 * and its edited result.
 *
 *   test_calculator_app WORKDIR
 */
#include "sdk_stand_in_edit.h"

#define editor_done calculator_editor_done /* the stand-in has one too */
#include "calculator.c"

int fw89_theme_size(enum fw89_size size) {
	(void)size;
	return 240;
}
void fw89_screen_set_title_badge(fw89_screen *s, const char *pill) {
	(void)s, (void)pill;
}
fw89_element fw89_screen_set_panel(fw89_screen *s, enum fw89_gap gap) {
	(void)s, (void)gap;
	return 0;
}
fw89_element fw89_panel_add_box(fw89_screen *s, fw89_element parent, uint32_t flags, enum fw89_gap gap) {
	(void)s, (void)parent, (void)flags, (void)gap;
	return 0;
}
fw89_element fw89_panel_add_text(
        fw89_screen *s, fw89_element parent, uint32_t flags, enum fw89_text_style style, enum fw89_color color, const char *text) {
	(void)s, (void)parent, (void)flags, (void)style, (void)color, (void)text;
	return 0;
}
int fw89_clipboard_set_text(const char *text) {
	(void)text;
	return 0;
}
int fw89_app_start(const char *id, const char *path) {
	(void)id, (void)path;
	return 0;
}

int main(int argc, char **argv) {
	if (argc < 2)
		return 2;
	work = argv[1];
	char cmd[300], file[128], tmp[140];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir -p '%s'", work, work);
	CHECK(system(cmd) == 0);
	CHECK(create(&the_app) == 0 && !extended && !c.memory_valid);
	extended = true;
	c.memory = 1.5;
	c.memory_valid = true;
	CHECK(save());
	fw89_screen_pop(the_app.top);
	CHECK(preferences_path(file));
	snprintf(tmp, sizeof(tmp), "%s.tmp", file);

	/* Only the .tmp is left, whole. */
	CHECK(rename(file, tmp) == 0);
	CHECK(create(&the_app) == 0 && extended && c.memory_valid && c.memory == 1.5);
	CHECK(access(tmp, F_OK) && !access(file, F_OK));
	fw89_screen_pop(the_app.top);

	/* The first save was cut itself: no number is read from its half. */
	unlink(file);
	write_all(tmp, "1 1 1 1 1.", 10);
	CHECK(create(&the_app) == 0 && !extended && !c.memory_valid);
	CHECK(access(tmp, F_OK) && access(file, F_OK));
	fw89_screen_pop(the_app.top);

	/* The right softkey deletes while there is something to delete, then it goes back. */
	const struct fw89_key right = {.type = FW89_KEY_PRESS, .role = FW89_KEY_ROLE_SOFT_RIGHT};
	CHECK(create(&the_app) == 0);
	calc_reset(&c);
	CHECK(!key(the_app.top, &right));
	calc_digit(&c, 7);
	CHECK(key(the_app.top, &right) && !strcmp(c.input, "0") && !key(the_app.top, &right));
	calc_digit(&c, 7);
	calc_apply(&c, CALC_ADD);
	CHECK(key(the_app.top, &right));

	/* An edited result goes on in the calculation; what isn't a number doesn't. */
	const char *why = NULL;
	calc_reset(&c);
	calc_digit(&c, 6);
	calc_apply(&c, CALC_EQUAL);
	CHECK(calculator_editor_done(the_app.top, "12.5", &why, NULL) && !strcmp(c.input, "12.5"));
	calc_apply(&c, CALC_ADD);
	CHECK(calculator_editor_done(the_app.top, "-2", &why, NULL));
	calc_apply(&c, CALC_EQUAL);
	CHECK(!strcmp(c.input, "10.5"));
	calc_reset(&c);
	CHECK(calculator_editor_done(the_app.top, "2e30", &why, NULL) && !strcmp(c.input, "2e30"));
	calc_apply(&c, CALC_EQUAL);
	CHECK(calculator_editor_done(the_app.top, "10.5", &why, NULL));
	static const char *const wrong[] = {"", "12a", "nan", "inf", "0x10", "1e999", "1 2"};
	for (size_t i = 0; i < sizeof(wrong) / sizeof(*wrong); i++) {
		why = NULL;
		CHECK(!calculator_editor_done(the_app.top, wrong[i], &why, NULL) && why);
	}
	CHECK(!strcmp(c.input, "10.5"));
	fw89_screen_pop(the_app.top);

	printf("test_calculator_app: %s\n", failures ? "FAIL" : "OK");
	return failures ? 1 : 0;
}
