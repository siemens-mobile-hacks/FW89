/* SPDX-License-Identifier: MIT */
/*
 * Prints what ui/theme/scheme.c makes of the built-in schemes and of .7cscheme files, for
 * test_scheme.py: a line of the colours per variant.
 */
#include <stdio.h>
#include <stdlib.h>

#include "ui/scheme.h"

static void print_palette(const uint32_t *palette) {
	for (unsigned c = 0; c < UI_C_COUNT; c++)
		printf(" %08X", (unsigned)palette[c]);
	printf("\n");
}

int main(int argc, char **argv) {
	static uint32_t palette[UI_C_COUNT];
	static struct ui_scheme s;
	for (unsigned i = 0; argc == 1 && i < ui_scheme_builtins(); i++) {
		for (unsigned light = 0; light < 2; light++) {
			ui_scheme_builtin_palette(i, light, palette);
			printf("%s %u", ui_scheme_builtin_id(i), light);
			print_palette(palette);
		}
	}
	for (int i = 1; i < argc; i++) {
		FILE *f = fopen(argv[i], "rb");
		if (!f)
			return 2;
		fseek(f, 0, SEEK_END);
		size_t size = (size_t)ftell(f);
		rewind(f);
		/* Exactly the file's size, so that ASan sees a read past it. */
		char *json = malloc(size ? size : 1);
		if (!json || fread(json, 1, size, f) != size)
			return 2;
		fclose(f);
		int ret = ui_scheme_parse(json, size, &s);
		free(json);
		printf("file %d %u %u %u\n", ret, s.info.modes, s.info.unknown, s.info.low_contrast);
		if (ret)
			continue;
		printf("%s|%s|%s|%s|%s|%s\n", s.info.id, s.info.name, s.info.version, s.info.author,
		        s.info.licence, s.info.description);
		for (unsigned light = 0; light < 2; light++) {
			if (!(s.info.modes & 1u << light))
				continue;
			printf("%u", light);
			print_palette(s.palette[light]);
		}
	}
	return 0;
}
