/* SPDX-License-Identifier: MIT */
/* The files of speed dial, the main menu's layout and the softkeys (ui/sdk/speed.c, menu_store.c,
   target_file.c). Usage: test_target DIR */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include <fw89/system/speed.h>

#include "menu_store.h"
#include "platform/board.h"
#include "sdk_port.h"

static int failures;
#define CHECK(x) \
	do { \
		if (!(x)) { \
			printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); \
			failures++; \
		} \
	} while (0)

static char dir[256];

/* The E71 and the SK65 have no key for the switcher. */
static bool switcher_key = true;
const char *platform_board_key(unsigned int role, bool *unset) {
	(void)role;
	*unset = false;
	return switcher_key ? "browser" : NULL;
}

static const char *in(const char *name) {
	static char path[320];
	snprintf(path, sizeof(path), "%s/%s", dir, name);
	return path;
}

static void write_file(const char *name, const void *data, size_t len) {
	int fd = open(in(name), O_WRONLY | O_CREAT | O_TRUNC, 0666);
	CHECK(fd >= 0 && write(fd, data, len) == (ssize_t)len);
	close(fd);
}

static long size_of(const char *name) {
	struct stat st;
	return stat(in(name), &st) ? -1 : (long)st.st_size;
}

static struct fw89_target target(const char *id, const char *name) {
	struct fw89_target t;
	snprintf(t.id, sizeof(t.id), "%s", id);
	snprintf(t.name, sizeof(t.name), "%s", name);
	return t;
}

/* A key's file as firmware before targets wrote it: 33 bytes of number and a check byte. */
static void old_number(unsigned key, const char *number) {
	unsigned char e[34] = {0};
	uint8_t v = 1;
	memcpy(e, number, strlen(number));
	for (unsigned i = 0; i < 33; i++)
		v = (uint8_t)(v * 31u + e[i]);
	e[33] = v;
	char name[] = "speeddial/0";
	name[10] = (char)('0' + key);
	write_file(name, e, sizeof(e));
}

static bool key_is(unsigned key, const char *id) {
	struct fw89_target t;
	return !speed_read(key, &t) && !strcmp(t.id, id);
}

static void speed(void) {
	struct fw89_target t;

	CHECK(key_is(2, ""));
	old_number(2, "+79161234567");
	CHECK(key_is(2, "tel:+79161234567"));
	old_number(3, "");
	CHECK(key_is(3, ""));

	/* A number stays in the old format: older firmware reads it. */
	t = target("tel:5550100", "");
	CHECK(!speed_write(4, &t));
	CHECK(size_of("speeddial/4") == 34 && key_is(4, "tel:5550100"));
	t = target("tel:12a", "");
	CHECK(speed_write(4, &t) == -EINVAL);
	t = target("tel:", "");
	CHECK(speed_write(4, &t) == -EINVAL);
	t = target("tel:123456789012345678901234567890123", "");
	CHECK(speed_write(4, &t) == -EINVAL);
	CHECK(key_is(4, "tel:5550100"));

	/* An app in the place of a number, and back. */
	t = target("app:calculator", "Калькулятор");
	CHECK(!speed_write(2, &t));
	memset(&t, 0, sizeof(t));
	CHECK(!speed_read(2, &t) && !strcmp(t.id, "app:calculator") && !strcmp(t.name, "Калькулятор"));
	t = target("tel:112", "");
	CHECK(!speed_write(2, &t) && key_is(2, "tel:112"));

	/* The longest jar path. */
	char path[FW89_TARGET_ID_MAX] = "java:/card/";
	memset(path + strlen(path), 'x', sizeof(path) - 1 - strlen(path));
	path[sizeof(path) - 1] = 0;
	t = target(path, "Game");
	CHECK(!speed_write(5, &t) && key_is(5, path));

	/* A cut in the middle of a replace: the whole .tmp is the file, a part of one is not. */
	CHECK(!rename(in("speeddial/5"), "swap.tmp"));
	CHECK(!rename("swap.tmp", in("speeddial/5.tmp")));
	CHECK(key_is(5, path) && size_of("speeddial/5.tmp") < 0);
	char part[40] = "FWT1";
	CHECK(!unlink(in("speeddial/5")));
	write_file("speeddial/5.tmp", part, sizeof(part));
	CHECK(key_is(5, ""));

	/* Damage is an error, not another target. */
	t = target("set:sound", "Sound");
	CHECK(!speed_write(6, &t));
	int fd = open(in("speeddial/6"), O_WRONLY);
	CHECK(pwrite(fd, "z", 1, 14) == 1);
	close(fd);
	CHECK(speed_read(6, &t) < 0 && !t.id[0]);
	CHECK(!speed_write(6, NULL) && key_is(6, ""));

	/* Settings reset keeps the numbers. */
	t = target("set:sound", "Sound");
	CHECK(!speed_write(7, &t));
	CHECK(!speed_reset() && key_is(7, "") && key_is(2, "tel:112") && key_is(4, "tel:5550100"));
	CHECK(speed_write(0, &t) == -EINVAL && speed_write(10, &t) == -EINVAL);
}

static bool place_is(unsigned place, const char *id, bool own) {
	const char *is, *name;
	bool chosen;
	menu_store_get(place, &is, &name, &chosen);
	return !strcmp(is, id) && chosen == own;
}

static int set(unsigned place, const char *id, const char *name) {
	return menu_store_set(&(struct menu_change){place, id, name}, 1);
}

static int reset_menu(void) {
	return menu_store_reset(0, FW89_MENU_PLACES);
}

static int reset_softkeys(void) {
	return menu_store_reset(FW89_PLACE_SOFT_LEFT, FW89_PLACES - FW89_PLACE_SOFT_LEFT);
}

static void menu(void) {
	const char *id, *name;
	bool own;

	CHECK(place_is(0, "app:contacts", false) && place_is(8, "app:gallery", false));
	CHECK(place_is(FW89_MENU_OTHER, "", false) && place_is(FW89_PLACES, "", false));
	CHECK(set(FW89_MENU_OTHER, "app:music", "") == -EINVAL);
	CHECK(set(FW89_PLACES, "app:music", "") == -EINVAL);
	CHECK(set(1, "tel:112", "") == -EINVAL);
	CHECK(size_of("mainmenu/layout") < 0);

	CHECK(!set(8, "app:alarm", "Alarm clock") && !set(1, "", ""));
	menu_store_forget(); /* a restart */
	menu_store_get(8, &id, &name, &own);
	CHECK(own && !strcmp(id, "app:alarm") && !strcmp(name, "Alarm clock"));
	CHECK(place_is(1, "", true) && place_is(0, "app:contacts", false));

	/* Two places in one save. */
	const struct menu_change swap[] = {{0, "app:alarm", "Alarm clock"}, {8, "app:contacts", ""}};
	CHECK(!menu_store_set(swap, 2));
	menu_store_forget();
	CHECK(place_is(0, "app:alarm", true) && place_is(8, "app:contacts", true));

	/* The default chosen again is the default, also after an update that changes it. */
	CHECK(!set(0, "app:contacts", "Contacts"));
	menu_store_forget();
	CHECK(place_is(0, "app:contacts", false) && place_is(8, "app:contacts", true));

	/* A damaged file: the defaults, and it can be written again. */
	write_file("mainmenu/layout", "FWT1damaged", 11);
	menu_store_forget();
	CHECK(place_is(8, "app:gallery", false) && place_is(1, "app:developer", false));
	CHECK(!set(2, "set:display/theme", "Theme"));
	menu_store_forget();
	CHECK(place_is(2, "set:display/theme", true));

	/* A save that fails changes nothing. */
	if (getuid()) {
		CHECK(!chmod(in("mainmenu"), 0500));
		CHECK(set(3, "app:notes", "Notes") < 0 && place_is(3, "app:camera", false));
		CHECK(!chmod(in("mainmenu"), 0700));
	}

	CHECK(!reset_menu() && place_is(2, "app:agave", false));
	CHECK(size_of("mainmenu/layout") < 0 && !reset_menu());
	menu_store_forget();
}

/* The softkeys share the menu's file, and each is reset without the other. */
static void softkeys(void) {
	enum { LEFT = FW89_PLACE_SOFT_LEFT, RIGHT = FW89_PLACE_SOFT_RIGHT };
	switcher_key = false;
	CHECK(place_is(LEFT, "app:music", false) && place_is(RIGHT, "app:phonemenu", false));
	switcher_key = true;
	CHECK(place_is(LEFT, "app:music", false) && place_is(RIGHT, "app:files", false));
	CHECK(set(LEFT, "tel:112", "") == -EINVAL && size_of("mainmenu/layout") < 0);

	CHECK(!set(LEFT, "java:/data/Java/duel.jar", "Duel") && !set(RIGHT, "", ""));
	CHECK(!set(8, "app:alarm", "Alarm clock"));
	menu_store_forget(); /* a restart */
	CHECK(place_is(LEFT, "java:/data/Java/duel.jar", true) && place_is(RIGHT, "", true));
	CHECK(place_is(8, "app:alarm", true));

	CHECK(!reset_menu());
	menu_store_forget();
	CHECK(place_is(8, "app:gallery", false) && place_is(LEFT, "java:/data/Java/duel.jar", true));
	CHECK(!set(8, "app:alarm", "Alarm clock") && !reset_softkeys());
	menu_store_forget();
	CHECK(place_is(LEFT, "app:music", false) && place_is(RIGHT, "app:files", false));
	CHECK(place_is(8, "app:alarm", true) && !reset_menu() && size_of("mainmenu/layout") < 0);

	write_file("mainmenu/layout", "FWT1damaged", 11);
	menu_store_forget();
	CHECK(place_is(LEFT, "app:music", false) && place_is(RIGHT, "app:files", false));
	CHECK(!set(LEFT, "set:sound", "Sound"));
	menu_store_forget();
	CHECK(place_is(LEFT, "set:sound", true));
	CHECK(!menu_store_reset(0, FW89_PLACES) && size_of("mainmenu/layout") < 0);
	menu_store_forget();
}

/* The other keys of the idle screen, which alone can have actions. */
static void idle_keys(void) {
	static char id[FW89_TARGET_ID_MAX], name[FW89_TARGET_NAME_MAX];
	CHECK(place_is(FW89_PLACE_CENTER, FW89_TARGET_MENU, false) && place_is(FW89_PLACE_UP, "", false));
	CHECK(place_is(FW89_PLACE_SEND, "act:call-list", false));
	CHECK(place_is(FW89_PLACE_DIGITS, "act:dial:1", false));
	CHECK(place_is(FW89_PLACE_DIGITS + 9, "act:dial:*", false));
	CHECK(place_is(FW89_PLACES - 1, "act:dial:#", false));
	CHECK(set(1, FW89_TARGET_MENU, "") == -EINVAL && !set(FW89_PLACE_UP, FW89_TARGET_MENU, "Menu"));

	/* Every place changed, with the longest targets: the file is still read whole. */
	memset(id, 'x', sizeof(id) - 1);
	memcpy(id, "java:", 5);
	memset(name, 'n', sizeof(name) - 1);
	for (unsigned i = 0; i < FW89_PLACES; i++)
		CHECK(i == FW89_MENU_OTHER || !set(i, id, name));
	menu_store_forget();
	for (unsigned i = 0; i < FW89_PLACES; i++)
		CHECK(i == FW89_MENU_OTHER || place_is(i, id, true));
	CHECK(!reset_menu() && !reset_softkeys() && size_of("mainmenu/layout") < 0);
	menu_store_forget();
}

/* Reading at every start leaves a drive without FW89's folder as it is. */
enum fw89_card_state fw89_card_get_state(void) {
	return FW89_CARD_NONE;
}

static void no_folder(void) {
	char none[sizeof(dir) + 8];
	struct stat st;
	snprintf(none, sizeof(none), "%s/none", dir);
	sdk_port_set_dirs(none, none);
	CHECK(place_is(FW89_PLACE_SOFT_LEFT, "app:music", false) && stat(none, &st));
	menu_store_forget();
	sdk_port_set_dirs(dir, dir);
}

int main(int argc, char *argv[]) {
	if (argc != 2)
		return 2;
	snprintf(dir, sizeof(dir), "%s", argv[1]);
	mkdir(dir, 0700);
	sdk_port_set_dirs(dir, dir);
	mkdir(in("speeddial"), 0700);
	mkdir(in("mainmenu"), 0700);
	static const char *const files[] = {"speeddial/2", "speeddial/3", "speeddial/4", "speeddial/5",
	        "speeddial/5.tmp", "speeddial/6", "speeddial/7", "mainmenu/layout"};
	for (unsigned i = 0; i < sizeof(files) / sizeof(files[0]); i++)
		unlink(in(files[i]));
	speed();
	menu();
	softkeys();
	idle_keys();
	no_folder();
	printf("%s test_target\n", failures ? "FAIL" : "PASS");
	return failures ? 1 : 0;
}
