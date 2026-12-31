/* SPDX-License-Identifier: MIT */
/* What a user sees as one package (sdk/src/store_packages.c), on a store of the test's. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include <fw89/system/program.h>
#include <fw89/system/store.h>

#include "check.h"

#define UI   FW89_MODULE_UI
#define PROG FW89_MODULE_CONSOLE
#define LIB  FW89_MODULE_LIBRARY
#define FILE_KIND FW89_STORE_FILES

static const struct module {
	const char *name, *title, *bundle;
	int kind;
	uint32_t size;
	const char *libraries[3];
	int state;
	bool hidden, system;
} all[] = {
        /* By name, as the store has them. */
        {"aacdec", "HE-AAC decoder", "codecs", LIB, 100, {"core"}, 0, false, true},
        {"calculator", "Calculator", "calculator", UI, 10, {"core"}, 0, false, false},
        {"codecs", "Audio codecs", "codecs", LIB, 200, {"core"}, 0, false, true},
        {"engine", "Engine", "video", LIB, 300, {"core", "ffmpeg"}, 0, false, false},
        {"ffmpeg", "FFmpeg video decoders", "ffmpeg", LIB, 2000, {"core"}, 0, false, false},
        {"game", NULL, "game", PROG, 7, {"core", "libtext"}, FW89_STORE_WAITING, false, false},
        {"icons", "Icon packs", "icons", LIB, 1, {"core"}, 0, false, true},
        {"icons", "Icon packs", "icons", FILE_KIND, 360, {0}, 0, false, false},
        {"j2me", "phoneME Java", "j2me", UI, 20, {"core", "javavm"}, 0, true, false},
        {"j2me", "phoneME Java", "j2me", FILE_KIND, 700, {0}, 0, false, false},
        {"javavm", NULL, "j2me", LIB, 1600, {"core"}, 0, false, false},
        {"textutil", "Text tools", "writer", LIB, 40, {"core"}, 0, false, false},
        {"video", "Video", "video", UI, 30, {"core", "engine", "ffmpeg"}, 0, false, false},
        {"writer", "Writer", "writer", UI, 50, {"core", "textutil"}, 0, false, false},
        {"writer-help", "Writer's help", "writer", UI, 5, {"core"}, 0, true, false},
        {"zreader", "Reader", "zreader", UI, 60, {"core", "textutil"}, 0, false, false},
};
#define N (int)(sizeof(all) / sizeof(all[0]))
static bool gone[N];

static const struct module *at(int index) {
	for (int i = 0; i < N; i++)
		if (!gone[i] && index-- == 0)
			return &all[i];
	return NULL;
}

int fw89_store_count(void) {
	int n = 0;
	while (at(n))
		n++;
	return n;
}

int fw89_store_item(int index, struct fw89_store_item *out) {
	const struct module *m = at(index);
	if (!m)
		return -ENOENT;
	*out = (struct fw89_store_item){.name = m->name,
	        .title = m->title,
	        .version = "1.2",
	        .bundle = m->bundle,
	        .missing = m->state ? "libtext" : "",
	        .kind = m->kind,
	        .state = m->state,
	        .icon = m->kind == UI ? FW89_ICON_CARDS : FW89_ICON_NONE,
	        .hidden = m->hidden,
	        .system = m->system,
	        .size = m->size};
	return 0;
}

int fw89_store_find(const char *name) {
	const struct module *m;
	for (int i = 0; (m = at(i)) != NULL; i++)
		if (m->kind != FILE_KIND && !strcmp(m->name, name))
			return i;
	return -ENOENT;
}

int fw89_store_library(int index, unsigned k, char *name, size_t len) {
	const struct module *m = at(index);
	if (!m || k >= 3 || !m->libraries[k])
		return 0;
	snprintf(name, len, "%s", m->libraries[k]);
	return 1;
}

int fw89_name_compare(const char *a, const char *b) {
	return strcmp(a, b);
}

/* As the store uninstalls TARGET: a package's modules but the libraries that others use, or one. */
static void uninstall(const char *target) {
	const size_t n = strcspn(target, ".");
	bool goes[N] = {0};
	for (int i = 0; i < N; i++) {
		const char *name = strcmp(target + n, ".so") ? all[i].bundle : all[i].name;
		goes[i] = strlen(name) == n && !strncmp(name, target, n);
		for (int j = 0; goes[i] && all[i].kind == LIB && j < N; j++)
			for (int k = 0; k < 3 && all[j].libraries[k]; k++)
				if (!gone[j] && strcmp(all[j].bundle, all[i].bundle) &&
				        !strcmp(all[j].libraries[k], all[i].name))
					goes[i] = false;
	}
	for (int i = 0; i < N; i++)
		gone[i] |= goes[i];
}

static struct fw89_store_package get(const char *name) {
	struct fw89_store_package p = {0};
	CHECK_INT(fw89_store_package(name, &p), 0);
	return p;
}

static void test_list(void) {
	static const char *const titles[] = {"Calculator", "Reader", "Video", "Writer", "game",
	        "phoneME Java", "Audio codecs", "FFmpeg video decoders", "Icon packs", "Text tools"};
	struct fw89_store_package *p;
	const int n = fw89_store_packages(&p);
	uint32_t size = 0, sum = 0;
	unsigned parts = 0;
	CHECK_INT(n, 10);
	CHECK_INT(fw89_store_packages(NULL), 10);
	for (int i = 0; i < n; i++) {
		CHECK_STR(p[i].title, titles[i]);
		size += p[i].size;
		parts += p[i].parts;
	}
	for (int i = 0; i < N; i++)
		sum += all[i].size;
	CHECK_INT(size, sum); /* everything once */
	CHECK_INT(parts, N);
	free(p);
}

static void test_one(void) {
	struct fw89_store_package p = get("j2me");
	CHECK_INT(p.size, 2320); /* the app, its library and its files */
	CHECK_INT(p.parts, 3);
	CHECK_STR(p.app, "j2me");
	CHECK_STR(p.version, "1.2");
	CHECK_STR(p.target, "j2me.pkg89");
	CHECK_INT(p.icon, FW89_ICON_CARDS);
	CHECK_STR(p.users, "");
	p = get("javavm"); /* found by a part of it */
	CHECK_STR(p.name, "j2me");

	p = get("video");
	CHECK_INT(p.size, 330);
	CHECK_STR(p.app, "video");

	p = get("game");
	CHECK_STR(p.title, "game"); /* no friendly name */
	CHECK_INT(p.state, FW89_STORE_WAITING);
	CHECK_STR(p.missing, "libtext");
	CHECK_INT(p.kind, PROG);

	/* An app of the menu stands for its package, not a hidden one. */
	p = get("writer");
	CHECK_STR(p.app, "writer");
	CHECK_INT(p.size, 55);
	CHECK_INT(p.parts, 2);
	CHECK_INT(fw89_store_package("nothing", &p), -ENOENT);
}

static void test_shared(void) {
	/* A package's library that another one uses too. */
	struct fw89_store_package p = get("textutil");
	CHECK_STR(p.title, "Text tools");
	CHECK_STR(p.target, "textutil.so");
	CHECK_STR(p.users, "Writer, Reader");
	CHECK_STR(p.app, "");
	CHECK_INT(p.size, 40);

	/* A package of libraries: each user once, though two of its modules use it. */
	p = get("ffmpeg");
	CHECK_STR(p.users, "Video");
	CHECK_STR(p.target, "ffmpeg.pkg89");
	CHECK(!fw89_store_unused(&p));

	/* What the firmware opens; the library with the package's name gives the title. */
	p = get("codecs");
	CHECK_STR(p.title, "Audio codecs");
	CHECK_INT(p.size, 300);
	CHECK(p.system && !fw89_store_unused(&p));
	p = get("icons");
	CHECK(p.system && !fw89_store_unused(&p));
	CHECK_INT(p.size, 361);
	p = get("calculator");
	CHECK(!fw89_store_unused(&p));
}

static void test_titled(void) {
	char line[80];
	CHECK_STR(
	        fw89_store_titled("phoneME Java", "j2me.pkg89", "j2me uninstalled", line, sizeof(line)),
	        "phoneME Java uninstalled");
	CHECK_STR(fw89_store_titled(
	                  "Text tools", "textutil.so", "textutil.so uninstalled", line, sizeof(line)),
	        "Text tools uninstalled");
	CHECK_STR(fw89_store_titled(
	                  "phoneME Java", "j2me.pkg89", "j2meter uninstalled", line, sizeof(line)),
	        "j2meter uninstalled");
	CHECK_STR(fw89_store_titled("phoneME Java", "j2me.pkg89", "Close X first", line, sizeof(line)),
	        "Close X first");
}

static void test_uninstall(void) {
	struct fw89_store_package p = get("video");
	uninstall(p.target);
	CHECK_INT(fw89_store_find("engine"), -ENOENT); /* its own goes with it */
	p = get("ffmpeg");                             /* the shared one is left, unused */
	CHECK(fw89_store_unused(&p));

	p = get("writer");
	uninstall(p.target);
	CHECK_INT(fw89_store_find("writer-help"), -ENOENT);
	p = get("textutil");
	CHECK_STR(p.users, "Reader");
	CHECK_STR(p.target, "writer.pkg89"); /* all that is left of its package */
	p = get("zreader");
	uninstall(p.target);
	p = get("textutil");
	CHECK(fw89_store_unused(&p));
	uninstall(p.target);
	CHECK_INT(fw89_store_find("textutil"), -ENOENT);
	CHECK_INT(fw89_store_packages(NULL), 6);

	memset(gone, 1, sizeof(gone));
	struct fw89_store_package *none;
	CHECK_INT(fw89_store_packages(&none), 0);
	CHECK(!none);
}

int main(void) {
	test_list();
	test_one();
	test_shared();
	test_titled();
	test_uninstall();
	return check_result("test_store_packages");
}
