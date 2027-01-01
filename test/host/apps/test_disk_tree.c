/* SPDX-License-Identifier: MIT */
/* Disk usage's tree (apps/disk_usage/tree.c): totals, small files, the memory limit, cancelling
   and removing. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "sdk_port.h"
#include "tree.h"

const char *sdk_port_apps_dir(void) {
	return "/nowhere";
}
bool sdk_port_card_is_mounted(void);
bool sdk_port_card_is_mounted(void) {
	return false;
}
const char *sdk_port_card_apps_dir(void);
const char *sdk_port_card_apps_dir(void) {
	return NULL;
}

static int failures;
#define CHECK(c)                                                                  \
	do {                                                                          \
		if (!(c)) {                                                               \
			fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #c); \
			failures++;                                                           \
		}                                                                         \
	} while (0)

static char work[256];

static void file(const char *rel, off_t size) {
	char p[1024];
	snprintf(p, sizeof(p), "%s/%s", work, rel);
	int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	CHECK(fd >= 0 && ftruncate(fd, size) == 0);
	close(fd);
}

static void folder(const char *rel) {
	char p[1024];
	snprintf(p, sizeof(p), "%s/%s", work, rel);
	CHECK(mkdir(p, 0755) == 0);
}

static void fresh(void) {
	char cmd[600];
	snprintf(cmd, sizeof(cmd), "rm -rf '%s' && mkdir -p '%s'", work, work);
	CHECK(system(cmd) == 0);
}

static struct tree_node *read_all(struct tree_scan *w, size_t limit) {
	struct tree_node *t = NULL;
	tree_scan_init(w);
	if (limit)
		w->limit = limit;
	CHECK(tree_scan(w, work, &t) == 0 && t);
	return t;
}

/* Each folder's totals are its nodes' and the rest's. */
static void consistent(const struct tree_node *n) {
	uint64_t size = n->rest_bytes;
	uint32_t files = n->rest_files;
	for (const struct tree_node *k = n->kids; k; k = k->next) {
		CHECK(k->parent == n && !k->busy);
		size += k->size;
		files += k->files;
		if (k->dir)
			consistent(k);
	}
	CHECK(size == n->size && files == n->files);
}

static struct tree_node *find(struct tree_node *n, const char *name) {
	for (struct tree_node *k = n->kids; k; k = k->next)
		if (!strcmp(k->name, name))
			return k;
	return NULL;
}

static void test_scan(void) {
	struct tree_scan w;
	char p[TREE_PATH_MAX];
	unsigned n;
	fresh();
	folder("a");
	folder("a/deep");
	folder("empty");
	file("a/one", 100000);
	file("a/tiny", 10);
	file("a/deep/two", 300000);
	file("big", 200000);
	file("small1", 1);
	file("small2", TREE_SMALL - 1);
	CHECK(symlink("/", strcat(strcpy(p, work), "/link")) == 0);
	struct tree_node *t = read_all(&w, 0);
	CHECK(t->files == 6 && t->size == 600010 + TREE_SMALL && !t->partial);
	CHECK(t->rest_files == 2 && t->rest_bytes == TREE_SMALL);
	CHECK(w.files == t->files && w.bytes == t->size);
	consistent(t);
	struct tree_node **v = tree_sorted(t, &n);
	CHECK(n == 3 && !strcmp(v[0]->name, "a") && !strcmp(v[1]->name, "big") &&
	        !strcmp(v[2]->name, "empty"));
	free(v);

	struct tree_node *two = find(find(find(t, "a"), "deep"), "two");
	char want[TREE_PATH_MAX];
	snprintf(want, sizeof(want), "%s/a/deep/two", work);
	CHECK(two && tree_path(two, p, sizeof(p)) && !strcmp(p, want));
	CHECK(tree_path(two, p, strlen(want) + 1) && !tree_path(two, p, strlen(want)));
	tree_remove(find(find(t, "a"), "deep"));
	CHECK(t->files == 5 && t->size == 300010 + TREE_SMALL);
	consistent(t);
	v = tree_sorted(find(t, "empty"), &n);
	CHECK(!v && !n);
	tree_free(t);
}

static void test_limit(void) {
	struct tree_scan w;
	char name[64];
	uint64_t all = 0;
	fresh();
	for (int d = 0; d < 20; d++) {
		snprintf(name, sizeof(name), "d%d", d);
		folder(name);
		for (int i = 0; i < 100; i++) {
			off_t size = 5000 + 100 * d * i;
			snprintf(name, sizeof(name), "d%d/file number %d", d, i);
			file(name, size);
			all += (uint64_t)size;
		}
	}
	file("huge", 1 << 28);
	struct tree_node *t = read_all(&w, 32 * 1024);
	CHECK(w.used <= 32 * 1024 && w.small > TREE_SMALL);
	CHECK(t->files == 2001 && t->size == all + (1 << 28) && !t->partial);
	CHECK(find(t, "huge"));
	consistent(t);
	tree_free(t);

	/* More folders at once than fit: told, not hidden. */
	fresh();
	for (int d = 0; d < 300; d++) {
		snprintf(name, sizeof(name), "folder number %d", d);
		folder(name);
	}
	t = read_all(&w, 16 * 1024);
	CHECK(t->partial);
	consistent(t);
	tree_free(t);
}

static void test_deep(void) {
	struct tree_scan w;
	char rel[TREE_PATH_MAX * 2] = "d";
	fresh();
	while (strlen(work) + 1 + strlen(rel) < TREE_PATH_MAX - 8) {
		folder(rel);
		strcat(rel, "/d");
	}
	strcpy(strrchr(rel, '/'), "/f");
	file(rel, 5000);
	struct tree_node *t = read_all(&w, 0);
	CHECK(t->files == 1 && t->size == 5000);
	consistent(t);
	tree_free(t);
}

static void test_errors(void) {
	struct tree_scan w;
	struct tree_node *t;
	tree_scan_init(&w);
	CHECK(tree_scan(&w, "/nowhere at all", &t) == -ENOENT && !t);
	tree_scan_init(&w);
	tree_scan_cancel(&w);
	CHECK(tree_scan(&w, work, &t) == -ECANCELED && !t);
	if (geteuid() == 0)
		return;
	fresh();
	folder("locked");
	folder("open");
	file("open/f", 9000);
	char p[1024];
	snprintf(p, sizeof(p), "%s/locked", work);
	chmod(p, 0);
	t = read_all(&w, 0);
	CHECK(t->partial && find(t, "locked")->partial && !find(t, "open")->partial);
	CHECK(t->size == 9000);
	chmod(p, 0755);
	tree_free(t);
}

int main(int argc, char **argv) {
	if (argc != 2)
		return 2;
	snprintf(work, sizeof(work), "%s", argv[1]);
	test_scan();
	test_limit();
	test_deep();
	test_errors();
	fresh();
	printf("%s\n", failures ? "FAIL" : "PASS");
	return failures != 0;
}
