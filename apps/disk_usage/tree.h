/* SPDX-License-Identifier: MIT */
/*
 * What fills a drive, in a bounded amount of memory (after 7cmOS native/disk-usage). Sizes are
 * the files' lengths, as Files counts them. Small files are not kept one by one: their folder
 * holds their number and size. When the tree reaches its limit, the size that counts as small
 * doubles until it fits, folders included, so the totals stay exact and only detail is lost.
 * POSIX only (test/host/apps/test_disk_tree.c).
 */
#pragma once

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define TREE_PATH_MAX 512
#define TREE_LIMIT    (256 * 1024) /* bytes of nodes */
#define TREE_SMALL    4096         /* files under this are never kept */

struct tree_node {
	struct tree_node *parent, *kids, *next;
	uint64_t size;       /* of everything inside */
	uint64_t rest_bytes; /* of the files here that have no node */
	uint32_t files;      /* everything inside */
	uint32_t rest_files;
	bool dir;
	bool partial; /* something inside could not be read */
	bool busy;    /* not fully read yet */
	char name[];  /* the root's is its path */
};

struct tree_scan {
	int signal;
	void (*post)(int);
	size_t limit; /* bytes of nodes; TREE_LIMIT */
	uint64_t small;
	size_t used;
	pthread_mutex_t lock; /* the rest: the thread writes, the UI reads and sets cancel */
	uint32_t files;
	uint64_t bytes;
	char at[64]; /* the folder being read */
	bool cancel;
};

void tree_scan_init(struct tree_scan *w);
/* Reads path. 0 with *out, -ECANCELED, -ENOMEM, or the error of opening path itself. */
int tree_scan(struct tree_scan *w, const char *path, struct tree_node **out);
void tree_scan_cancel(struct tree_scan *w);

void tree_free(struct tree_node *n);
/* Takes n, which is gone from the drive, out of its parents' totals and frees it. */
void tree_remove(struct tree_node *n);
/* False if it doesn't fit. */
bool tree_path(const struct tree_node *n, char *out, size_t len);
/* The nodes in n, largest first; *count of them. NULL without memory or when there are none. */
struct tree_node **tree_sorted(const struct tree_node *n, unsigned *count);
