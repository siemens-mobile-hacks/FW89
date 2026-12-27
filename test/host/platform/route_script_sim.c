/* SPDX-License-Identifier: MIT */
/*
 * platform/audio/route_script.c on the host, printing what it would send in the format of
 * `tools/audio_scripts.py sim` (PMIC writes, DSP commands, "# " notes), for
 * test/host/tools/test_route_script.py.
 *
 *   route_script_sim FILE OFFSET WORDS REQUEST...
 *
 * FILE holds the script at byte OFFSET, WORDS long. A REQUEST is ENTRY[:SEL=VALUE,...] with ENTRY
 * on, off, e12, e13 or e14 and SEL a selector number (1-21) or "device" (the ASP rule's device;
 * without it ASP is taken as given). The requests share one state, as one `sim --entry a,b`.
 * Exit status 0, or 1 after "# error <errno>" when a request failed.
 */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "route_script.h"

/* tools/audio_scripts.py BOOT_SHADOW */
static uint8_t boot_shadow(unsigned int reg) {
	switch (reg) {
		case 0x40:
		case 0x41:
		case 0x45:
		case 0x50:
		case 0x51:
		case 0x53:
		case 0x54:
			return 0x39;
		case 0x44:
			return 0x79;
		case 0x42:
			return 0x04;
		case 0x5A:
			return 0x03;
		default:
			return 0;
	}
}

static int pmic(void *ctx, uint8_t reg, uint8_t value) {
	(void)ctx;
	printf("PMIC %02X = %02X\n", reg, value);
	return 0;
}

static int dsp(void *ctx, unsigned int pipe, uint16_t id, const uint16_t *w, size_t n) {
	(void)ctx;
	printf("DSP %u [%u]", id, pipe);
	for (size_t i = 0; i < n; i++)
		printf(" %04X", w[i]);
	printf("\n");
	return 0;
}

static int wait_ms(void *ctx, unsigned int ms) {
	(void)ctx;
	printf("# wait_ms %u\n", ms);
	return 0;
}

static int ext(void *ctx, unsigned int op, unsigned int value) {
	static const char *const names[] = {"ext_ls_mic", "?", "?", "ext_ls", "ext_mic"};

	(void)ctx;
	printf("# %s %u\n", names[op - 0x31], value);
	return 0;
}

static void vote(void *ctx, bool hold) {
	(void)ctx;
	printf("# vote %d\n", hold);
}

static void note(void *ctx, const char *what, unsigned int a, unsigned int b) {
	(void)ctx;
	printf("# %s %X %X\n", what, a, b);
}

static const struct rs_ops ops = {pmic, dsp, wait_ms, ext, vote, note, NULL};

int main(int argc, char **argv) {
	if (argc < 4) {
		fprintf(stderr, "usage: %s FILE OFFSET WORDS REQUEST...\n", argv[0]);
		return 2;
	}
	long offset = strtol(argv[2], NULL, 0), words = strtol(argv[3], NULL, 0);
	FILE *f = fopen(argv[1], "rb");
	uint16_t *w = calloc((size_t)words, 2);
	uint8_t shadow[RS_PMIC_COUNT];
	struct rs_state st;

	if (!f || !w || fseek(f, offset, SEEK_SET) || fread(w, 2, (size_t)words, f) != (size_t)words) {
		fprintf(stderr, "can't read %ld words at %ld from %s\n", words, offset, argv[1]);
		return 2;
	}
	fclose(f);
	if (rs_script_check(w, (size_t)words) < 0) {
		fprintf(stderr, "not a script\n");
		return 2;
	}
	for (unsigned int r = 0; r < RS_PMIC_COUNT; r++)
		shadow[r] = boot_shadow(RS_PMIC_FIRST + r);
	rs_init(&st, w, (size_t)words, &ops, NULL, shadow);

	for (int i = 4; i < argc; i++) {
		static const char *const entries[] = {"on", "off", "e12", "e13", "e14"};
		char *spec = argv[i], *sels = strchr(spec, ':');
		uint8_t sel[RS_SELECTORS] = {0};
		int device = RS_ASP_GIVEN;
		unsigned int entry = 0;

		if (sels)
			*sels++ = 0;
		for (unsigned int e = 0; e < 5; e++)
			if (strcmp(spec, entries[e]) == 0)
				entry = RS_ON + e;
		if (!entry) {
			fprintf(stderr, "bad entry %s\n", spec);
			return 2;
		}
		for (char *tok = sels ? strtok(sels, ",") : NULL; tok; tok = strtok(NULL, ",")) {
			char *eq = strchr(tok, '=');

			if (!eq)
				return 2;
			*eq = 0;
			if (strcmp(tok, "device") == 0)
				device = atoi(eq + 1);
			else if (atoi(tok) >= 1 && atoi(tok) <= (int)RS_SELECTORS)
				sel[atoi(tok) - 1] = (uint8_t)strtol(eq + 1, NULL, 0);
			else
				return 2;
		}
		printf("# entry %s\n", spec);
		int ret = rs_request(&st, entry, sel, device);

		if (ret < 0) {
			printf("# error %d\n", -ret);
			free(w);
			return 1;
		}
		if (device != RS_ASP_GIVEN)
			printf("# asp %u\n", sel[RS_SEL_ASP - 1]);
	}
	free(w);
	return 0;
}
