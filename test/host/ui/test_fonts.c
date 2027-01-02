/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <fw89/fs.h>
#include <fw89/system/fonts.h>
#include "ui/core.h"

void ui_assert_failed(void) {
	abort();
}
const char *fw89_path_file_name(const char *path) {
	const char *p = strrchr(path, '/');
	return p ? p + 1 : path;
}

int main(int argc, char **argv) {
	assert(argc == 3);
	unlink(FONT_DIR "/1");
	unlink(FONT_DIR "/selected");
	lv_init();
	lv_display_create(UI_SCREEN_W, UI_SCREEN_H);
	ui_fonts_start();
	struct fw89_font_job *j = NULL;
	assert(fw89_font_open(argv[0], &j) < 0 && !j);
	assert(fw89_font_open(argv[2], &j) == -ENODATA && !j);
	assert(!fw89_font_open(argv[1], &j));
	uint16_t preview[100 * 100];
	fw89_font_preview(j, preview, 100, 100, 0, 0xffff);
	unsigned ink = 0;
	for (unsigned i = 0; i < 100 * 100; i++)
		ink += preview[i] != 0xffff;
	assert(ink > 100);
	assert(fw89_font_install(j) == -EINVAL);
	int r;
	do
		r = fw89_font_step(j);
	while (r >= 0 && r < 1000);
	assert(r == 1000);
	assert(fw89_font_install(j) == 1);
	assert(fw89_font_install(j) == -EEXIST);
	fw89_font_close(j);
	const lv_font_t *body = ui_font(UI_T_BODY);
	char name[FW89_FONT_NAME];
	assert(!fw89_font_name(1, name) && !strcmp(name, "sans-regular.ttf"));
	assert(!fw89_font_select(FW89_FONT_NORMAL, 1));
	assert(fw89_font_selected(FW89_FONT_BOLD) == 1);
	assert(fw89_font_selected(FW89_FONT_CLOCK) == 0);
	lv_font_glyph_dsc_t d;
	assert(lv_font_get_glyph_dsc(body, &d, 'A', 0) && d.resolved_font == body);
	assert(lv_font_get_glyph_dsc(body, &d, 0x416, 0) && d.resolved_font == body);
	assert(lv_font_get_glyph_dsc(body, &d, 0x3b1, 0) &&
	        d.resolved_font == ui_builtin_font(UI_T_BODY));
	assert(!fw89_font_reset());
	assert(lv_font_get_glyph_dsc(body, &d, 'A', 0) &&
	        d.resolved_font == ui_builtin_font(UI_T_BODY));
	FILE *f = fopen(FONT_DIR "/1", "r+b");
	assert(f && !fseek(f, -1, SEEK_END));
	int last = fgetc(f);
	printf("Installed size %ld bytes\n", ftell(f));
	assert(!fseek(f, -1, SEEK_END));
	fputc(last ^ 1, f);
	fclose(f);
	assert(fw89_font_select(FW89_FONT_NORMAL, 1) < 0 && !fw89_font_selected(FW89_FONT_NORMAL));
	assert(!fw89_font_remove(1));
	unlink(FONT_DIR "/selected");
	lv_deinit();
	return 0;
}
