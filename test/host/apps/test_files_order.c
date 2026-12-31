/* SPDX-License-Identifier: MIT */
/* The order of the drives (apps/files/files.c, included; enum fw89_drive): Phone, Cache, Config,
   Apps, Memory card, on phones that have all of them, no card slot, or FW89's own disk alone. */
#include <fw89/system/bus.h>
#include <errno.h>
#include <sys/stat.h>

#include "sdk_stand_in.h"

static bool slot, stock_ffs, packages, card;

static int fake_stat(const char *path, struct stat *st) {
	bool volume = !strcmp(path, "/cache") || !strcmp(path, "/config");
	memset(st, 0, sizeof(*st));
	st->st_mode = S_IFDIR | 0755;
	return volume && stock_ffs ? 0 : -1;
}
#define stat(path, st) fake_stat(path, st)
#include "../../../apps/files/files.c"

bool fw89_device_has_card_slot(void) {
	return slot;
}
bool fw89_store_available(void) {
	return packages;
}
int fw89_store_count(void) {
	return 0;
}
void fw89_status_get(struct fw89_status *st) {
	memset(st, 0, sizeof(*st));
	st->card = card ? FW89_CARD_MOUNTED : FW89_CARD_NONE;
}
bool fw89_path_is_within(const char *path, const char *dir) {
	size_t n = strlen(dir);
	return !strncmp(path, dir, n) && (path[n] == '/' || !path[n]);
}

/* The drives listed, as "/data /app". */
static const char *listed(void) {
	static char text[64];
	int d[DRIVE_COUNT];
	unsigned n = files_drives(d);
	text[0] = 0;
	for (unsigned i = 0; i < n; i++) {
		CHECK(files_drive_of(files_drive_root(d[i])) == d[i]);
		strcat(strcat(text, i ? " " : ""), files_drive_root(d[i]));
	}
	return text;
}

int main(void) {
	(void)the_app;
	slot = stock_ffs = packages = true;
	CHECK(!strcmp(listed(), "/data /cache /config /app /card")); /* the card's row stays without one */
	card = true;
	CHECK(!strcmp(listed(), "/data /cache /config /app /card"));
	stock_ffs = false;
	CHECK(!strcmp(listed(), "/data /app /card"));
	slot = card = false;
	CHECK(!strcmp(listed(), "/data /app"));
	packages = false;
	CHECK(!strcmp(listed(), "/data"));
	CHECK(!strcmp(files_drive_name(DRIVE_CARD), "files.card"));
	CHECK(!strcmp(files_drive_name(DRIVE_APPS), "files.apps"));
	CHECK(!strcmp(files_drive_name(DRIVE_CONFIG), "files.config"));
	puts(failures ? "test_files_order: FAIL" : "test_files_order: ok");
	return failures != 0;
}
